#include "query5.hpp"
#include <iostream>
#include <fstream>
#include <thread>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <iterator>
#include <cstring>
#include <cstdlib>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>

// ---------------------------------------------------------------
// Generic helpers
// ---------------------------------------------------------------

// Converts "1994-01-01" to 19940101 (integer comparison is faster than string comparison)
static int dateToInt(const std::string& d) {
    int v = 0;
    for (char c : d)
        if (c >= '0' && c <= '9') v = v * 10 + (c - '0');
    return v;
}

// ---------------------------------------------------------------
// Fast field parsers for the '|' separated .tbl format.
// Every parser consumes the field AND its trailing '|'.
// ---------------------------------------------------------------
static inline void skipField(const char*& p) {
    while (*p != '|') ++p;
    ++p;
}

static inline int parseInt(const char*& p) {
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    int v = 0;
    while (*p != '|') { v = v * 10 + (*p - '0'); ++p; }
    ++p;
    return neg ? -v : v;
}

// Parses a decimal such as "33078.94". The digits are collected as an exact integer and
// divided by a power of ten, which gives the correctly rounded double (same as strtod).
static inline double parseDouble(const char*& p) {
    static const double pow10[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9,
                                   1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18};
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    long long m = 0;
    int frac = 0;
    bool seen_dot = false;
    while (*p != '|') {
        if (*p == '.') {
            seen_dot = true;
        } else {
            m = m * 10 + (*p - '0');
            if (seen_dot) ++frac;
        }
        ++p;
    }
    ++p;
    double v = static_cast<double>(m) / pow10[frac];
    return neg ? -v : v;
}

static inline std::string parseString(const char*& p) {
    const char* start = p;
    while (*p != '|') ++p;
    std::string s(start, p - start);
    ++p;
    return s;
}

// "1994-01-01|" -> 19940101
static inline int parseDate(const char*& p) {
    int v = 0;
    while (*p != '|') {
        if (*p >= '0' && *p <= '9') v = v * 10 + (*p - '0');
        ++p;
    }
    ++p;
    return v;
}

// Moves p to the start of the next line (memchr is much faster than a byte-by-byte loop)
static inline void skipRestOfLine(const char*& p, const char* end) {
    const void* nl = memchr(p, '\n', static_cast<size_t>(end - p));
    p = nl ? static_cast<const char*>(nl) + 1 : end;
}

// ---------------------------------------------------------------
// File chunking with dynamic scheduling.
// The file is memory-mapped and cut into many small chunks (4 MiB), each one aligned to a line start.
// Worker threads grab the next free chunk from an atomic counter, so a slow thread or a busy core
// never leaves the other threads waiting at the end (better load balance than one big range per thread).
// Chunk boundaries do NOT depend on the thread count, and every chunk writes its own result slot,
// so the final answer is bit-for-bit identical for any number of threads.
// ---------------------------------------------------------------
static const size_t kChunkBytes = 4u << 20;

struct MappedFile {
    const char* data = nullptr;
    size_t size = 0;
    std::vector<size_t> bound;                       // chunk i = [bound[i], bound[i+1])

    ~MappedFile() { if (data) munmap(const_cast<char*>(data), size); }

    bool openFile(const std::string& path) {
        int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) {
            std::cerr << "Cannot open file: " << path << std::endl;
            return false;
        }
        struct stat st;
        if (fstat(fd, &st) != 0) {
            std::cerr << "Cannot stat file: " << path << std::endl;
            close(fd);
            return false;
        }
        size = static_cast<size_t>(st.st_size);
        if (size == 0) { close(fd); return true; }   // empty file = zero chunks
        void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (map == MAP_FAILED) {
            std::cerr << "Cannot memory-map file: " << path << std::endl;
            size = 0;
            return false;
        }
        madvise(map, size, MADV_SEQUENTIAL);
        data = static_cast<const char*>(map);

        size_t n = (size + kChunkBytes - 1) / kChunkBytes;
        bound.assign(n + 1, 0);
        bound[n] = size;
        for (size_t i = 1; i < n; ++i) {             // move every boundary to the next line start
            size_t pos = i * kChunkBytes;
            const void* nl = memchr(data + pos, '\n', size - pos);
            bound[i] = nl ? static_cast<size_t>(static_cast<const char*>(nl) - data) + 1 : size;
        }
        return true;
    }

    size_t chunks() const { return bound.empty() ? 0 : bound.size() - 1; }

    // Calls fn(chunk_index, begin, end) for every chunk, spread over num_threads threads.
    template <typename F>
    void run(int num_threads, F fn) const {
        const size_t n = chunks();
        if (n == 0) return;
        std::atomic<size_t> next(0);
        auto worker = [&]() {
            for (;;) {
                size_t c = next.fetch_add(1);
                if (c >= n) break;
                fn(c, data + bound[c], data + bound[c + 1]);
            }
        };
        size_t nt = std::min<size_t>(static_cast<size_t>(std::max(1, num_threads)), n);
        std::vector<std::thread> threads;
        for (size_t t = 1; t < nt; ++t) threads.emplace_back(worker);
        worker();                                    // the calling thread works too
        for (auto& th : threads) th.join();
    }
};

// Loads a SMALL table into one vector. parseLine(p, end, out) parses ONE line, appends to out
// and advances p. (Only used for customer/supplier/nation/region.)
template <typename T, typename F>
static bool loadSmallTable(const std::string& path, int num_threads, std::vector<T>& out, F parseLine) {
    out.clear();
    MappedFile f;
    if (!f.openFile(path)) return false;
    std::vector<std::vector<T>> parts(f.chunks());
    f.run(num_threads, [&](size_t c, const char* p, const char* end) {
        while (p < end) {
            if (*p == '\n') { ++p; continue; }       // skip blank lines
            parseLine(p, end, parts[c]);
        }
    });
    for (auto& v : parts) out.insert(out.end(), v.begin(), v.end());
    return true;
}

// ---------------------------------------------------------------
// 1) Command line arguments
// ---------------------------------------------------------------
bool parseArgs(int argc, char* argv[], std::string& r_name, std::string& start_date, std::string& end_date, int& num_threads, std::string& table_path, std::string& result_path) {
    num_threads = 0;
    for (int i = 1; i < argc; ++i) {
        std::string key = argv[i];
        if (i + 1 >= argc) {
            std::cerr << "Missing value for " << key << std::endl;
            return false;
        }
        std::string val = argv[++i];
        if      (key == "--r_name")      r_name = val;
        else if (key == "--start_date")  start_date = val;
        else if (key == "--end_date")    end_date = val;
        else if (key == "--threads")     num_threads = std::atoi(val.c_str());
        else if (key == "--table_path")  table_path = val;
        else if (key == "--result_path") result_path = val;
        else {
            std::cerr << "Unknown argument: " << key << std::endl;
            return false;
        }
    }
    if (r_name.empty() || start_date.empty() || end_date.empty() ||
        table_path.empty() || result_path.empty() || num_threads < 1) {
        std::cerr << "Usage: ./tpch_query5 --r_name ASIA --start_date 1994-01-01 --end_date 1995-01-01 "
                     "--threads 4 --table_path /path/to/tables --result_path /path/to/results" << std::endl;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------
// 2) Data reading: only the small tables are loaded into memory
// ---------------------------------------------------------------
bool readTPCHData(const std::string& table_path, int num_threads,
                  std::vector<Customer>& customer_data,
                  std::vector<Supplier>& supplier_data,
                  std::vector<Nation>& nation_data,
                  std::vector<Region>& region_data) {
    std::string dir = table_path;
    if (!dir.empty() && dir.back() != '/') dir += '/';

    // customer: c_custkey | c_name | c_address | c_nationkey | ...
    if (!loadSmallTable(dir + "customer.tbl", num_threads, customer_data,
            [](const char*& p, const char* end, std::vector<Customer>& out) {
                Customer c;
                c.c_custkey = parseInt(p);
                skipField(p); skipField(p);
                c.c_nationkey = parseInt(p);
                skipRestOfLine(p, end);
                out.push_back(c);
            })) return false;

    // supplier: s_suppkey | s_name | s_address | s_nationkey | ...
    if (!loadSmallTable(dir + "supplier.tbl", num_threads, supplier_data,
            [](const char*& p, const char* end, std::vector<Supplier>& out) {
                Supplier s;
                s.s_suppkey = parseInt(p);
                skipField(p); skipField(p);
                s.s_nationkey = parseInt(p);
                skipRestOfLine(p, end);
                out.push_back(s);
            })) return false;

    // nation: n_nationkey | n_name | n_regionkey | ...
    if (!loadSmallTable(dir + "nation.tbl", num_threads, nation_data,
            [](const char*& p, const char* end, std::vector<Nation>& out) {
                Nation n;
                n.n_nationkey = parseInt(p);
                n.n_name = parseString(p);
                n.n_regionkey = parseInt(p);
                skipRestOfLine(p, end);
                out.push_back(n);
            })) return false;

    // region: r_regionkey | r_name | ...
    if (!loadSmallTable(dir + "region.tbl", num_threads, region_data,
            [](const char*& p, const char* end, std::vector<Region>& out) {
                Region r;
                r.r_regionkey = parseInt(p);
                r.r_name = parseString(p);
                skipRestOfLine(p, end);
                out.push_back(r);
            })) return false;

    return true;
}

// ---------------------------------------------------------------
// 3) Query 5 (multithreaded, streaming)
// ---------------------------------------------------------------
bool executeQuery5(const std::string& table_path,
                   const std::string& r_name, const std::string& start_date, const std::string& end_date, int num_threads,
                   const std::vector<Customer>& customer_data,
                   const std::vector<Supplier>& supplier_data,
                   const std::vector<Nation>& nation_data,
                   const std::vector<Region>& region_data,
                   std::map<std::string, double>& results) {
    if (num_threads < 1) num_threads = 1;
    std::string dir = table_path;
    if (!dir.empty() && dir.back() != '/') dir += '/';
    const int d_start = dateToInt(start_date);
    const int d_end   = dateToInt(end_date);

    // Step 1: find the region key for r_name (e.g. ASIA)
    int region_key = -1;
    for (const auto& r : region_data)
        if (r.r_name == r_name) { region_key = r.r_regionkey; break; }
    if (region_key < 0) {
        std::cerr << "Region not found: " << r_name << std::endl;
        return false;
    }

    // Step 2: nations belonging to that region
    int max_nation = -1;
    for (const auto& n : nation_data) max_nation = std::max(max_nation, n.n_nationkey);
    if (max_nation < 0 || max_nation > 120) {
        std::cerr << "Unexpected nation keys in nation.tbl" << std::endl;
        return false;
    }
    std::vector<std::string> nation_name(max_nation + 1);
    std::vector<char> in_region(max_nation + 1, 0);
    for (const auto& n : nation_data) {
        if (n.n_regionkey == region_key) {
            in_region[n.n_nationkey] = 1;
            nation_name[n.n_nationkey] = n.n_name;
        }
    }
    auto regionNation = [&](int nk) -> bool { return nk >= 0 && nk <= max_nation && in_region[nk]; };

    // The lookup tables are flat arrays indexed by key (-1 = "not in this region").
    // An array lookup is much faster than a hash-map lookup in the hot lineitem loop.

    // Step 3: suppliers located in those nations (suppkey -> nationkey)
    int max_supp = 0;
    for (const auto& s : supplier_data) max_supp = std::max(max_supp, s.s_suppkey);
    std::vector<signed char> supp_nation(static_cast<size_t>(max_supp) + 1, -1);
    for (const auto& s : supplier_data)
        if (s.s_suppkey >= 0 && regionNation(s.s_nationkey)) supp_nation[s.s_suppkey] = static_cast<signed char>(s.s_nationkey);

    // Step 4: customers located in those nations (custkey -> nationkey)
    int max_cust = 0;
    for (const auto& c : customer_data) max_cust = std::max(max_cust, c.c_custkey);
    std::vector<signed char> cust_nation(static_cast<size_t>(max_cust) + 1, -1);
    for (const auto& c : customer_data)
        if (c.c_custkey >= 0 && regionNation(c.c_nationkey)) cust_nation[c.c_custkey] = static_cast<signed char>(c.c_nationkey);

    // Optional timing of the two big phases: run with  Q5_PHASES=1 ./tpch_query5 ...
    const bool show_phases = std::getenv("Q5_PHASES") != nullptr;
    auto now = []() { return std::chrono::steady_clock::now(); };
    auto elapsed = [](std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
    };
    auto tp0 = now();

    // Step 5: stream orders.tbl. Each chunk keeps ONLY the orders that are inside the date range
    // and placed by a customer of the region (a few percent of all orders).
    struct OrderHit { int key; signed char nation; };
    MappedFile ofile;
    if (!ofile.openFile(dir + "orders.tbl")) return false;
    std::vector<std::vector<OrderHit>> hits(ofile.chunks());
    ofile.run(num_threads, [&](size_t c, const char* p, const char* end) {
        std::vector<OrderHit>& h = hits[c];
        while (p < end) {
            if (*p == '\n') { ++p; continue; }
            int okey = parseInt(p);                  // o_orderkey
            int ckey = parseInt(p);                  // o_custkey
            skipField(p); skipField(p);              // o_orderstatus, o_totalprice
            int odate = parseDate(p);                // o_orderdate
            skipRestOfLine(p, end);
            if (odate < d_start || odate >= d_end) continue;
            if (ckey < 0 || ckey > max_cust) continue;
            signed char cn = cust_nation[ckey];
            if (cn >= 0) h.push_back({okey, cn});
        }
    });

    // Merge the (small) hit lists into a flat array: orderkey -> customer nationkey
    int max_order = 0;
    for (const auto& h : hits)
        for (const auto& o : h) max_order = std::max(max_order, o.key);
    std::vector<signed char> order_nation(static_cast<size_t>(max_order) + 1, -1);
    for (const auto& h : hits)
        for (const auto& o : h)
            if (o.key >= 0) order_nation[o.key] = o.nation;

    auto tp1 = now();

    // Step 6: stream lineitem.tbl (the biggest file). Every chunk adds into its own revenue array.
    const size_t slots = static_cast<size_t>(max_nation) + 1;
    MappedFile lfile;
    if (!lfile.openFile(dir + "lineitem.tbl")) return false;
    std::vector<std::vector<double>> chunk_rev(lfile.chunks(), std::vector<double>(slots, 0.0));
    lfile.run(num_threads, [&](size_t c, const char* p, const char* end) {
        double* rev = chunk_rev[c].data();
        while (p < end) {
            if (*p == '\n') { ++p; continue; }
            int okey = parseInt(p);                  // l_orderkey
#ifdef FAST_SKIP
            // ~97% of lineitems belong to orders that are not in the region/date range:
            // look the order up right away and jump to the next line without parsing the rest.
            signed char on = (okey >= 0 && okey <= max_order) ? order_nation[okey] : -1;
            if (on < 0) { skipRestOfLine(p, end); continue; }
            skipField(p);                            // l_partkey
            int skey = parseInt(p);                  // l_suppkey
            skipField(p); skipField(p);              // l_linenumber, l_quantity
            double price = parseDouble(p);           // l_extendedprice
            double disc  = parseDouble(p);           // l_discount
            skipRestOfLine(p, end);
            if (skey < 0 || skey > max_supp) continue;
            if (supp_nation[skey] != on) continue;
#else
            skipField(p);                            // l_partkey
            int skey = parseInt(p);                  // l_suppkey
            skipField(p); skipField(p);              // l_linenumber, l_quantity
            double price = parseDouble(p);           // l_extendedprice
            double disc  = parseDouble(p);           // l_discount
            skipRestOfLine(p, end);
            if (okey < 0 || okey > max_order) continue;
            signed char on = order_nation[okey];
            if (on < 0) continue;                    // order not in region / date range
            if (skey < 0 || skey > max_supp) continue;
            // Join condition: c_nationkey = s_nationkey (supp_nation is -1 for suppliers outside the region)
            if (supp_nation[skey] != on) continue;
#endif
            rev[on] += price * (1.0 - disc);
        }
    });

    auto tp2 = now();
    if (show_phases)
        std::cerr << "[phase] orders: " << elapsed(tp0, tp1) << " ms, lineitem: " << elapsed(tp1, tp2) << " ms" << std::endl;

    // Step 7: merge the per-chunk results in chunk order (same order for every thread count)
    results.clear();
    for (int nk = 0; nk <= max_nation; ++nk) {
        if (!in_region[nk]) continue;
        double sum = 0.0;
        for (const auto& rev : chunk_rev) sum += rev[nk];
        if (sum > 0.0) results[nation_name[nk]] = sum;
    }
    return true;
}

// ---------------------------------------------------------------
// 4) Output (revenue descending)
// ---------------------------------------------------------------
bool outputResults(const std::string& result_path, const std::map<std::string, double>& results) {
    std::vector<std::pair<std::string, double>> rows(results.begin(), results.end());
    std::sort(rows.begin(), rows.end(),
              [](const std::pair<std::string, double>& a, const std::pair<std::string, double>& b) {
                  return a.second > b.second;
              });

    // If result_path is a directory, create the result file inside it
    std::string path = result_path;
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        if (path.back() != '/') path += '/';
        path += "query5_result.txt";
    }

    std::ofstream out(path);
    if (!out) {
        std::cerr << "Cannot open result file: " << path << std::endl;
        return false;
    }

    out.setf(std::ios::fixed);
    out.precision(4);
    std::cout.setf(std::ios::fixed);
    std::cout.precision(4);

    out << "n_name|revenue\n";
    std::cout << "n_name | revenue\n";
    for (const auto& r : rows) {
        out << r.first << "|" << r.second << "\n";
        std::cout << r.first << " | " << r.second << "\n";
    }
    std::cout << "Result saved to: " << path << std::endl;
    return true;
}
