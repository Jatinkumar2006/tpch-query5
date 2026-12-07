#include "query5.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <chrono>

int main(int argc, char* argv[]) {
    std::string r_name, start_date, end_date, table_path, result_path;
    int num_threads;

    if (!parseArgs(argc, argv, r_name, start_date, end_date, num_threads, table_path, result_path)) {
        std::cerr << "Failed to parse command line arguments." << std::endl;
        return 1;
    }

    std::vector<Customer> customer_data;
    std::vector<Order> orders_data;
    std::vector<LineItem> lineitem_data;
    std::vector<Supplier> supplier_data;
    std::vector<Nation> nation_data;
    std::vector<Region> region_data;

    using clock = std::chrono::steady_clock;
    auto t0 = clock::now();

    if (!readTPCHData(table_path, num_threads, customer_data, orders_data, lineitem_data, supplier_data, nation_data, region_data)) {
        std::cerr << "Failed to read TPCH data." << std::endl;
        return 1;
    }
    auto t1 = clock::now();

    std::map<std::string, double> results;

    if (!executeQuery5(r_name, start_date, end_date, num_threads, customer_data, orders_data, lineitem_data, supplier_data, nation_data, region_data, results)) {
        std::cerr << "Failed to execute TPCH Query 5." << std::endl;
        return 1;
    }
    auto t2 = clock::now();

    if (!outputResults(result_path, results)) {
        std::cerr << "Failed to output results." << std::endl;
        return 1;
    }

    auto ms = [](clock::time_point a, clock::time_point b) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
    };
    std::cout << "Threads: " << num_threads << std::endl;
    std::cout << "Data loading time : " << ms(t0, t1) << " ms" << std::endl;
    std::cout << "Query exec time   : " << ms(t1, t2) << " ms" << std::endl;
    std::cout << "Total time        : " << ms(t0, t2) << " ms" << std::endl;
    std::cout << "TPCH Query 5 implementation completed." << std::endl;
    return 0;
}
