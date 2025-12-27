# Term-Project-05---Repository

Project Goal:
The goal of this project is to implement a recent policy from a published reasearch paper, in zsim, and perform benchmark testing on it. While comparing it to an existing policy like LRU, LFU, SRRIP, and Rand.

Paper Sources:
- [PACIPV paper](https://dl.acm.org/doi/10.1145/3695053.3730993#summary-abstract)
- [EAF paper](https://dl.acm.org/doi/10.1145/2370816.2370868)
- [CARE POLICY](https://ieeexplore.ieee.org/stamp/stamp.jsp?tp=&arnumber=10071125)

## Project Structure
- `PACIPV/`: Contains the implementation of the PACIPV replacment policy(files init.cpp and new PACIPV_REPL header file, goes in src dir for zsim).
- `EAF/`: Contains the implementation of the EAF replacement policy.
- `CARE/`: Contains the implementation of the CARE replacement policy, but the performance is not very well, so we did not include it in the report.
- `plots_and_results/`: Contains the plots and results generated from the experiments and also the program used to parse the results to make the graphs
- `README.md`: This file, containing an overview of the project structure and instructions.
- `plots_and_results/plot.py`: Script to generate plots from benchmark results.
- `plots_and_results/benchmark_output`: Folder containing benchmark results used to generate the plots.


## How to make the graphs
enter this command in the terminal to regenerate the graphs from your benchmark results folder:
python plot.py "C:\path\to\plots_and_results" --out results.csv --plots plots

## modified or added zsim files
for PACIPV:
- `zsim/src/init.cpp`: Modified to include PACIPV and EAF policies as an option.
- `zsim/src/PACIPV.h`: new header file for PACIPV policy.
- `zsim/configs/hw4/PACIPV/` : Configuration folder for PACIPV policy same as the default LRU policy expet L3 cache changed to 16MB and PACIPV specific output dir and policy type set to PACIPV.

for EAF:
- `zsim/src/init.cpp`: Modified to include PACIPV and EAF policies as an option.
- `zsim/src/eaf_repl.h`: New header file for EAF replacement policy implementation.
- `zsim/src/bloom_filter.h`: Bloom filter implementation for tracking evicted addresses.
- `zsim/src/victim_tag_store.h`: Victim tag store wrapper managing Bloom filter operations.
- `zsim/configs/hw4/EAF/`: Configuration folder for EAF policy (same as LRU except L3 cache set to 16MB, EAF-specific output directory, and policy type set to EAF).

## run benchmarks instructions
1. Navigate to the zsim directory in your terminal.
2. run source venv/bin/activate and source setup_env to activate the virtual environment if its already created if not follow instructions on `https://github.com/sabujlaskar/casim-csce614#`
3. make sure the modified and added files are in the zsim directory (so under zsim/src/ and zsim/configs/hw4/)
4. run the all_run.sh script located in the zsim directory to execute all benchmarks for a single policy(you will have to find and replace to change policys).

```bash
# Example commands
[jacob.a.barker@linux2 ~]$ cd casim-csce614
[jacob.a.barker@linux2 casim-csce614]$ source venv/bin/activate
(venv) [jacob.a.barker@linux2 casim-csce614]$ source setup_env
(venv) [jacob.a.barker@linux2 casim-csce614]$ cd zsim/
(venv) [jacob.a.barker@linux2 zsim]$ ./all_run.sh
```


