# TPCH Query 5 — C++ Multithreading Project

## Overview
The objective of this project is to implement **TPC-H Query 5** in C++ using multithreading to optimize data processing and query execution.

1. Understand **Query 5** detailed below.
2. Generate input data for the query using the [TPCH Data Generation Tool](https://github.com/electrum/tpch-dbgen).
3. Clone the current repository to your personal GitHub account.
4. Complete the incomplete functions in the `query5.cpp` file.
5. Compile and run the program, capturing the output for both **1 thread** and **4 threads**.
6. Share the link to your completed repository via email along with the required submission details below.

---

## Submission Requirements
Reply to the assignment email with the following details:

| S.No. | Item | Description |
| :--- | :--- | :--- |
| **1** | **GitHub Link** | Share the GitHub repository link with your completed code. Ensure the program compiles cleanly and produces the expected result. |
| **2** | **Final Result** | Provide the final query output at **SF2 (Scale Factor 2)**. |
| **3** | **Runtime** | Share the execution runtime metrics for both **single-threaded** and **4-threaded** runs. |
| **4** | **Screenshot** | Attach a screenshot showing the program executing with the final output visible. |

> **Note:** Submissions missing any of the 4 details listed above will be considered incomplete.

---

## TPC-H Query 5
```sql
SELECT 
    n_name, 
    SUM(l_extendedprice * (1 - l_discount)) AS revenue 
FROM 
    customer, 
    orders, 
    lineitem, 
    supplier, 
    nation, 
    region 
WHERE 
    c_custkey = o_custkey 
    AND l_orderkey = o_orderkey 
    AND l_suppkey = s_suppkey 
    AND c_nationkey = s_nationkey 
    AND s_nationkey = n_nationkey 
    AND n_regionkey = r_regionkey 
    AND r_name = 'ASIA' 
    AND o_orderdate >= '1994-01-01' 
    AND o_orderdate < '1995-01-01' 
GROUP BY 
    n_name 
ORDER BY 
    revenue DESC;
```

---

## Prerequisites
* **CMake:** Version `3.10` or higher
* **C++ Compiler:** Supporting `C++11` or later (e.g., `g++`, `clang++`)
* **Dataset:** Generate benchmark tables at **Scale Factor 2 (SF2)** using the [TPCH Data Generation Tool](https://github.com/electrum/tpch-dbgen)

---

## Building the Project

1. **Clone the repository:**
   ```bash
   git clone <repository-url>
   cd tpch-query5-cpp
   ```

2. **Create a build directory and navigate into it:**
   ```bash
   mkdir build
   cd build
   ```

3. **Generate the build files with CMake:**
   ```bash
   cmake ..
   ```

4. **Compile the project:**
   ```bash
   make
   ```

---

## Running the Program

### Single-Threaded Execution
Run the executable with `--threads 1`:
```bash
./tpch_query5 --r_name ASIA --start_date 1994-01-01 --end_date 1995-01-01 --threads 1 --table_path /path/to/tables --result_path /path/to/results
```

### Multi-Threaded Execution
Specify the desired thread count (e.g., `--threads 4`):
```bash
./tpch_query5 --r_name ASIA --start_date 1994-01-01 --end_date 1995-01-01 --threads 4 --table_path /path/to/tables --result_path /path/to/results
```

---

## Generating a Report
1. Execute the program with your target parameters.
2. Check the generated output files in the specified `--result_path`.
3. Compare execution times to analyze performance gains between single-threaded and multi-threaded runs.

---

## Rationale Behind Speedup
* **Parallelization:** Dividing the workload across multiple threads allows concurrent data processing, reducing overall execution time.
* **Efficiency:** Multithreading improves throughput for both I/O-bound tasks (reading `.tbl` files) and CPU-bound tasks (filtering, hashing, and joining tables).
* **Scalability:** Performance scales with the number of available CPU cores up to the point where thread synchronization and management overhead become significant.

---

## Additional Notes
* Ensure that all TPC-H `.tbl` data files are properly generated and accessible in the specified `--table_path`.
* Adjust the `--threads` parameter according to your hardware capabilities and dataset size.

---

## Troubleshooting
If you run into issues during building or execution, verify the following:
* All required dependencies (`cmake`, C++11 compiler, `pthread`) are installed.
* The TPC-H input data is properly formatted and located at the exact `--table_path`.
* All command-line flags and directory paths are spelled correctly.

---

## Benchmark Results (`SF2`, `ASIA`, `1994-01-01` to `1995-01-01`)

### Query Output

| Nation | Revenue |
| :--- | :--- |
| **INDONESIA** | `115979499.6518` |
| **CHINA** | `109568736.2163` |
| **INDIA** | `106258458.1656` |
| **JAPAN** | `104738341.0311` |
| **VIETNAM** | `98052109.1293` |

### Execution Runtime

| Threads | Load Time | Query Time | Total Time |
| :---: | :---: | :---: | :---: |
| **1** | `1917 ms` | `47 ms` | `1964 ms` |
| **4** | `1108 ms` | `30 ms` | `1138 ms` |

> **Environment Note:** Measured on a **4-core GitHub Codespace** with the `.tbl` files stored in `/dev/shm` (RAM). When reading directly from the Codespace disk, loading is I/O-bound (`~6 s`) and thread count makes little difference.
