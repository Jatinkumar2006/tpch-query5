#include "query5.hpp"
#include <iostream>
#include <fstream>
#include <thread>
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

// Runs fn(thread_id, begin, end) on num_threads threads, splitting [0, total) into equal ranges
template <typename F>
static void parallelFor(int num_threads, size_t total, F fn) {
    std::vector<std::thread> threads;
    size_t chunk = (total + num_threads - 1) / num_threads;
    for (int t = 0; t < num_threads; ++t) {
        size_t b = std::min(total, static_cast<size_t>(t) * chunk);
        size_t e = std::min(total, b + chunk);
        threads.emplace_back(fn, t, b, e);
    }
    for (auto& th : threads) th.join();
}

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

// Moves p to the start of the next line
static inline void skipRestOfLine(const char*& p, const char* end) {
    while (p < end && *p != '\n') ++p;
    if (p < end) ++p;
}

// ---------------------------------------------------------------
// Parallel table loader.
// The file is memory-mapped and cut into num_threads byte ranges. Each range is moved forward
// to the next line start, so every thread parses only complete lines into its own vector.
// The per-thread vectors are then concatenated.
// parseLine(p, end, out) must parse ONE line starting at p, append to out and advance p.
// ---------------------------------------------------------------
template <typename T, typename F>
static bool loadTable(const std::string& path, int num_threads, std::vector<T>& out, F parseLine) {
    int fd = open(path.c_str(), O_RDONLY);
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
    size_t size = static_cast<size_t>(st.st_size);
    out.clear();
    if (size == 0) {
        close(fd);
        return true;
    }

    void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        std::cerr << "Cannot memory-map file: " << path << std::endl;
        return false;
    }
    madvise(map, size, MADV_SEQUENTIAL);
    const char* data = static_cast<const char*>(map);

    // Tiny files are not worth splitting
    int n = (size < (1u << 20)) ? 1 : std::max(1, num_threads);

    // Chunk boundaries, each one aligned to the start of a line
    std::vector<size_t> bound(n + 1, 0);
    bound[n] = size;
    for (int i = 1; i < n; ++i) {
        size_t pos = size * static_cast<size_t>(i) / n;
        const void* nl = memchr(data + pos, '\n', size - pos);
        bound[i] = nl ? static_cast<size_t>(static_cast<const char*>(nl) - data) + 1 : size;
    }

    std::vector<std::vector<T>> parts(n);
    std::vector<std::thread> threads;
    for (int i = 0; i < n; ++i) {
        threads.emplace_back([&, i]() {
            const char* p = data + bound[i];
            const char* end = data + bound[i + 1];
            std::vector<T>& local = parts[i];
            local.reserve((bound[i + 1] - bound[i]) / 100);   // rough guess, avoids many reallocations
            while (p < end) {
                if (*p == '\n') { ++p; continue; }            // skip blank lines
                parseLine(p, end, local);
            }
        });
    }
    for (auto& th : threads) th.join();
    munmap(map, size);

    // Concatenate the per-thread results
    size_t total = 0;
    for (const auto& v : parts) total += v.size();
    out.reserve(total);
    for (auto& v : parts) {
        out.insert(out.end(), std::make_move_iterator(v.begin()), std::make_move_iterator(v.end()));
        std::vector<T>().swap(v);                             // free memory early
    }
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
// 2) Data reading (.tbl files), parsed in parallel
// ---------------------------------------------------------------
bool readTPCHData(const std::string& table_path, int num_threads,
                  std::vector<Customer>& customer_data,
                  std::vector<Order>& orders_data,
                  std::vector<LineItem>& lineitem_data,
                  std::vector<Supplier>& supplier_data,
                  std::vector<Nation>& nation_data,
                  std::vector<Region>& region_data) {
    std::string dir = table_path;
    if (!dir.empty() && dir.back() != '/') dir += '/';

    // customer: c_custkey | c_name | c_address | c_nationkey | ...
    if (!loadTable(dir + "customer.tbl", num_threads, customer_data,
            [](const char*& p, const char* end, std::vector<Customer>& out) {
                Customer c;
                c.c_custkey = parseInt(p);
                skipField(p); skipField(p);
                c.c_nationkey = parseInt(p);
                skipRestOfLine(p, end);
                out.push_back(c);
            })) return false;

    // orders: o_orderkey | o_custkey | o_orderstatus | o_totalprice | o_orderdate | ...
    if (!loadTable(dir + "orders.tbl", num_threads, orders_data,
            [](const char*& p, const char* end, std::vector<Order>& out) {
                Order o;
                o.o_orderkey = parseInt(p);
                o.o_custkey = parseInt(p);
                skipField(p); skipField(p);
                o.o_orderdate = parseDate(p);
                skipRestOfLine(p, end);
                out.push_back(o);
            })) return false;

    // lineitem: l_orderkey | l_partkey | l_suppkey | l_linenumber | l_quantity | l_extendedprice | l_discount | ...
    if (!loadTable(dir + "lineitem.tbl", num_threads, lineitem_data,
            [](const char*& p, const char* end, std::vector<LineItem>& out) {
                LineItem l;
                l.l_orderkey = parseInt(p);
                skipField(p);
                l.l_suppkey = parseInt(p);
                skipField(p); skipField(p);
                l.l_extendedprice = parseDouble(p);
                l.l_discount = parseDouble(p);
                skipRestOfLine(p, end);
                out.push_back(l);
            })) return false;

    // supplier: s_suppkey | s_name | s_address | s_nationkey | ...
    if (!loadTable(dir + "supplier.tbl", num_threads, supplier_data,
            [](const char*& p, const char* end, std::vector<Supplier>& out) {
                Supplier s;
                s.s_suppkey = parseInt(p);
                skipField(p); skipField(p);
                s.s_nationkey = parseInt(p);
                skipRestOfLine(p, end);
                out.push_back(s);
            })) return false;

    // nation: n_nationkey | n_name | n_regionkey | ...
    if (!loadTable(dir + "nation.tbl", num_threads, nation_data,
            [](const char*& p, const char* end, std::vector<Nation>& out) {
                Nation n;
                n.n_nationkey = parseInt(p);
                n.n_name = parseString(p);
                n.n_regionkey = parseInt(p);
                skipRestOfLine(p, end);
                out.push_back(n);
            })) return false;

    // region: r_regionkey | r_name | ...
    if (!loadTable(dir + "region.tbl", num_threads, region_data,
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
// 3) Query 5 (multithreaded)
// ---------------------------------------------------------------
bool executeQuery5(const std::string& r_name, const std::string& start_date, const std::string& end_date, int num_threads,
                   const std::vector<Customer>& customer_data,
                   const std::vector<Order>& orders_data,
                   const std::vector<LineItem>& lineitem_data,
                   const std::vector<Supplier>& supplier_data,
                   const std::vector<Nation>& nation_data,
                   const std::vector<Region>& region_data,
                   std::map<std::string, double>& results) {
    if (num_threads < 1) num_threads = 1;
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

    // The lookup tables below are flat arrays indexed by key (-1 = "not in this region").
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

    // Step 5: orders inside the date range placed by those customers (orderkey -> customer nationkey).
    // Order keys are unique, so threads write to different array slots and need no lock.
    int max_order = 0;
    for (const auto& o : orders_data) max_order = std::max(max_order, o.o_orderkey);
    std::vector<signed char> order_nation(static_cast<size_t>(max_order) + 1, -1);
    parallelFor(num_threads, orders_data.size(), [&](int, size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
            const Order& o = orders_data[i];
            if (o.o_orderdate < d_start || o.o_orderdate >= d_end) continue;
            if (o.o_custkey < 0 || o.o_custkey > max_cust) continue;
            signed char cn = cust_nation[o.o_custkey];
            if (cn >= 0) order_nation[o.o_orderkey] = cn;
        }
    });

    // Step 6: scan lineitem (the biggest table) in parallel.
    // Each thread keeps its own revenue array, so no locking is needed in the hot loop.
    std::vector<std::vector<double>> local(num_threads);
    const size_t slots = static_cast<size_t>(max_nation) + 1;
    parallelFor(num_threads, lineitem_data.size(), [&](int t, size_t begin, size_t end) {
        std::vector<double> rev(slots, 0.0);
        for (size_t i = begin; i < end; ++i) {
            const LineItem& li = lineitem_data[i];
            if (li.l_orderkey < 0 || li.l_orderkey > max_order) continue;
            signed char on = order_nation[li.l_orderkey];
            if (on < 0) continue;                                   // order not in region / date range
            if (li.l_suppkey < 0 || li.l_suppkey > max_supp) continue;
            // Join condition: c_nationkey = s_nationkey (supp_nation is -1 for suppliers outside the region)
            if (supp_nation[li.l_suppkey] != on) continue;
            rev[on] += li.l_extendedprice * (1.0 - li.l_discount);
        }
        local[t].swap(rev);
    });

    // Step 7: merge the per-thread results
    results.clear();
    for (int nk = 0; nk <= max_nation; ++nk) {
        if (!in_region[nk]) continue;
        double sum = 0.0;
        for (int t = 0; t < num_threads; ++t)
            if (!local[t].empty()) sum += local[t][nk];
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
