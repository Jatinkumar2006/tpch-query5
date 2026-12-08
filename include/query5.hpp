#ifndef QUERY5_HPP
#define QUERY5_HPP

#include <string>
#include <vector>
#include <map>

// Only the columns needed by Query 5 are stored, and only for the SMALL tables.
// orders and lineitem (the big files) are streamed inside executeQuery5 and never stored.
struct Customer { int c_custkey; int c_nationkey; };
struct Supplier { int s_suppkey; int s_nationkey; };
struct Nation   { int n_nationkey; std::string n_name; int n_regionkey; };
struct Region   { int r_regionkey; std::string r_name; };

// Function to parse command line arguments
bool parseArgs(int argc, char* argv[], std::string& r_name, std::string& start_date, std::string& end_date, int& num_threads, std::string& table_path, std::string& result_path);

// Reads the small tables (customer, supplier, nation, region) into memory.
bool readTPCHData(const std::string& table_path, int num_threads,
                  std::vector<Customer>& customer_data,
                  std::vector<Supplier>& supplier_data,
                  std::vector<Nation>& nation_data,
                  std::vector<Region>& region_data);

// Executes TPCH Query 5. Streams orders.tbl and lineitem.tbl from table_path with num_threads threads.
bool executeQuery5(const std::string& table_path,
                   const std::string& r_name, const std::string& start_date, const std::string& end_date, int num_threads,
                   const std::vector<Customer>& customer_data,
                   const std::vector<Supplier>& supplier_data,
                   const std::vector<Nation>& nation_data,
                   const std::vector<Region>& region_data,
                   std::map<std::string, double>& results);

// Function to output results to the specified path
bool outputResults(const std::string& result_path, const std::map<std::string, double>& results);

#endif // QUERY5_HPP
