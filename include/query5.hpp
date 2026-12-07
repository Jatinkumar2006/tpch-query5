#ifndef QUERY5_HPP
#define QUERY5_HPP

#include <string>
#include <vector>
#include <map>

// ---------------------------------------------------------------
// Only the columns needed by Query 5 are stored.
// (The original template used vector<map<string,string>>, which needs
//  far too much RAM at scale factor 2. Plain structs are much smaller.)
// ---------------------------------------------------------------
struct Customer { int c_custkey; int c_nationkey; };
struct Order    { int o_orderkey; int o_custkey; int o_orderdate; };   // date = YYYYMMDD
struct LineItem { int l_orderkey; int l_suppkey; double l_extendedprice; double l_discount; };
struct Supplier { int s_suppkey; int s_nationkey; };
struct Nation   { int n_nationkey; std::string n_name; int n_regionkey; };
struct Region   { int r_regionkey; std::string r_name; };

// Function to parse command line arguments
bool parseArgs(int argc, char* argv[], std::string& r_name, std::string& start_date, std::string& end_date, int& num_threads, std::string& table_path, std::string& result_path);

// Function to read TPCH data from the specified paths.
// The .tbl files are split into chunks and parsed by num_threads threads.
bool readTPCHData(const std::string& table_path, int num_threads,
                  std::vector<Customer>& customer_data,
                  std::vector<Order>& orders_data,
                  std::vector<LineItem>& lineitem_data,
                  std::vector<Supplier>& supplier_data,
                  std::vector<Nation>& nation_data,
                  std::vector<Region>& region_data);

// Function to execute TPCH Query 5 using multithreading
bool executeQuery5(const std::string& r_name, const std::string& start_date, const std::string& end_date, int num_threads,
                   const std::vector<Customer>& customer_data,
                   const std::vector<Order>& orders_data,
                   const std::vector<LineItem>& lineitem_data,
                   const std::vector<Supplier>& supplier_data,
                   const std::vector<Nation>& nation_data,
                   const std::vector<Region>& region_data,
                   std::map<std::string, double>& results);

// Function to output results to the specified path
bool outputResults(const std::string& result_path, const std::map<std::string, double>& results);

#endif // QUERY5_HPP
