# Data Processing Systems -- Fall '24 Coursework (Version 1)

## Introduction

The objective of this coursework is to practice implementing components in a (semi-) real system. Specifically, you will work as a group of five students and shall implement a symmetric hash join operator and two data source connectors in a data management system my group is developing called ***BOSS***. BOSS is a research prototype of a next-generation data management system built on some ideas we developed in my research group. There are no systems like it out there, so let us start by providing you with some background knowledge:

## Background

### Challenges in Data Management System design

An increasingly relevant problem in data management is the diversity of available systems (to get an impression, browse the database of databases: [https://dbdb.io](https://dbdb.io)). Many of these systems are hyper-specialized but, still, built from scratch. BOSS follows a different approach: data management system composition.

BOSS is composed of **Engines**, functional units that have an extremely simple, unified interface:

```C++
class Engine { Expression evaluate(Expression&&); }
```

This unified interface allows the free composition of Engines into execution pipelines (any engine can process the output of any other engine).

As queries progress through the system, they are passed from engine to engine in the form of **Expressions**. An expression must, therefore, allow the representation of an incoming query plan, a result that is to be returned to the client and any stage in between. Naturally, this means that a query has to represent code (i.e., plans) and data in a single representation. This idea is known as homoiconicity.

### A Primer on Homoiconicity (with a focus on BOSS)

The idea of homoiconicity became popular with LISP, a class of languages in which everything (data and code) is a list. BOSS Expressions follow a similar pattern: they can be thought of as lists but the first element (the head) is a Symbol (a special string that encodes a variable or function name). The remaining elements of the list are called the arguments.

In BOSS, the head encodes the name of an operator, the first (and second in the case of a join) argument its input. The remaining arguments are parameters of the operator (potentially as expressions as well). A select would, e.g., be written (in lisp-syntax) like this:

```other
(Select input (Where (Greater someAttribute 17)))
```

a top-n operator (returning the top 10 according to `someAttribute`) would look like this

```other
(Top input someAttribute 10)
```

This allows the representation of arbitrary operators (even beyond relational algebra).

### A Primer on Partial Query Evaluation

Queries are evaluated in steps, with each engine in a pipeline making "some" progress towards the final result: data loading, query optimization, execution and potentially more. An engine, therefore, evaluates a query "partially".

A query may, for example, come in as

```other
(GroupBy
(Select Lineitem
(Where Price > 17)) Count)
```

A storage engine would evaluate that (by replacing the Lineitem symbol with the content of the table) to

```other
(GroupBy (Select
(Table (Price (List 10 29 18 4 2))) (Where Price > 17))
Count)
```

An Evaluation engine would, finally, turn this into

```other
(Table (Count (List 2)))
```

### BOSS System Implementation

#### Constructing Expression Arguments

In an expression such as `(Table (Price (List 10 29 18 4 2)))`, the expression's arguments `10 29 18 4 2` are usually implemented as a `std::vector<Expression>`, `Expression` being a `std:variant<bool, int8_t, int32_t, int64_t, float, double, std::string, Symbol>`.

The Price column would be created in C++ with the following code:

```C++
ExpressionArguments arguments;
arguments.emplace_back(10);
arguments.emplace_back(29);
arguments.emplace_back(18);
arguments.emplace_back(4);
arguments.emplace_back(2);
auto priceColumn = ComplexExpression{"Price"_, {}, std::move(arguments), {}}

// The above code can be reduced to the single line below:
auto priceColumn = "Price"_(10, 29, 18, 4, 2);
```

This implementation works for a few arguments but would not scale well to represent, e.g., a column of data with 1000s or more values. For such cases, we implement **Span Arguments**.

#### Constructing Span Arguments

A Span Argument refers to contiguous data of the same type with simply a pointer and a size. Their API is inspired by (but not equivalent to) [std::span](https://en.cppreference.com/w/cpp/container/span). For convenience, BOSS Spans can also be constructed from a std::vector.

For example, the above arguments `10 29 18 4 2` are implemented as a Span with the following code:

```C++
auto span = boss::Span(std::vector<int64_t>{10, 29, 18, 4, 2});

SpanArguments spanArguments;
spanArguments.emplace_back(std::move(span)); // here only one Span, but there could be multiple ones
auto priceColumn = ComplexExpression{"Price"_, {}, {}, std::move(spanArguments)}

// The above code can be reduced to the single line below:
auto priceColumn = "Price"_(std::move(span));
// or even:
auto priceColumn = "Price"_(boss::Span(std::vector<int64_t>{10, 29, 18, 4, 2}));
```

#### Move-Only Constraint for Expression and Spans

Notice the [move semantic](https://hellocplusplus.com/move-semantics-the-basics) used for expression and span arguments: `std::move(arguments)`, `std::move(span)`, `std::move(spanArguments)`. Expression and Spans, and so ExpressionArguments and SpanArguments, can (and should) only be moved, and not copied. This is a design choice to avoid deep copies of nested expressions (and particularly when containing spans) which would cause performance issues. This makes the code for manipulating Expressions and Spans slightly more complex to write but guarantees, at compilation time, to prevent such performance issues.

#### Accessing Expression and Span Arguments

After the construction of a complex expression, access to the expression's arguments is read-only:

```C++
// If priceColumn contains expression arguments:
auto const& args = priceColumn.getDynamicArguments(); // similar with std::vector<Expression>
auto value = std::get<int64_t>(args[0]); // Expression is a std::variant

// If priceColumn contains span arguments:
auto const& spans = priceColumn.getSpanArguments();	  // similar with std::vector<SpanArgument>
auto const& span = std::get<Span<int64_t>>(spans[0]); // SpanArgument is a std::variant of all supported Span<T> types
```

For non-const access to the expression's arguments, an expression needs to be **decomposed**, i.e., a destructive move of the expression which extracts the arguments:

```C++
auto& [head, unused_, dynArgs, spanArgs] = std::move(priceColumn).decompose();
// Now, all the arguments in dynArgs and the spans in spanArgs can be modified,
// arguments can be added or removed
// ...
// Then, the expression can be reconstructed (unless not needed anymore)
priceColumn = ComplexExpression(std::move(head), {}, std::move(dynArgs), std::move(spanArgs));
```

* `dynArgs` is a std::vector<Expression> for which each argument can be accessed with `get<T>` (if the type is known) or a call to `visit([](auto&& typedArg){/*your code*/}, dynArgs[i])` similarly with standard [std::variant](https://en.cppreference.com/w/cpp/utility/variant) 
* `spanArgs` is a std::vector<SpanArgument> for which each span argument can be accessed with `get<Span<T>>` (if the type is known) or a call to `visit([](auto&& typedSpan){/*your code*/}, spanArgs[i])` similarly with standard [std::variant](https://en.cppreference.com/w/cpp/utility/variant) 

Examples of C++ code for expression manipulation are shown in Appendix 1.

## System Overview

In the context of this coursework, the execution pipeline is composed of five engines, including the two loader engines and the symmetric join engine that you will implement:

![Overview](https://lucid.app/publicSegments/view/085a188b-c38a-4efb-8963-ab36aff0c8b6/image.png)

#### Coordinator Engine (provided)

The first engine in the pipeline is the Coordinator engine. The role of this engine is to partition the input into batches of tuples and dispatch those batches for processing by the other engines (this is known as X100-style or vectorized query processing). For that, it takes the query to evaluate and the list of the other engines to execute. The Coordinator engine partitions the input data in batches and iteratively calls the rest of the execution pipeline (the other engines) with a modified version of the query for which only one batch of the data is passed as input.

For example, the following query:
```
(Select (Table (Price (List 10 29 18 4 2))) (Where Price > 17))
```

might be vectorized with the following queries:
```
(Select (Table (Price (List 10 29))) (Where Price > 17))
(Select (Table (Price (List 18 4 2))) (Where Price > 17))
```

Then, the coordinator gathers the following outputs from evaluating the queries with the rest of the execution pipeline:
```
(Table (Price (List 29)))
(Table (Price (List 18)))
```

and finally combine the outputs as:
```
(Table (Price (List 29 18)))
```

#### Loader Engines (to be implemented by you)

The two loader engines that you will implement process operators of the form `(GetColumnsRanged path (List Column1 ... ColumnN) rowStart rowEnd)` and return a `(Table ...)` expression. The rest of the query is left unevaluated. More details are provided in the task description.

For example, the (vectorized) queries:
```
(Select (GetColumnsRanged "path.xx" (List Price) 1 2) (Where Price > 17))
(Select (GetColumnsRanged "path.xx" (List Price) 3 5) (Where Price > 17))
```

shall be evaluated by a loader engine (that supports the data source format ".xx") to:
```
(Select (Table (Price (List 10 29))) (Where Price > 17))
(Select (Table (Price (List 18 4 2))) (Where Price > 17))
```

#### Symmetric Join Engine (to be implemented by you)

The Symmetric Join engine you will implement processes the Join operator, leaving the rest of the query unevaluated. More details are provided in the task description.

For example, the query:
```
(Join (Table (Key1 (List 1 2 3))) (Table (Key2 (List 3))) (Where (Equal Key1 Key2)))
```

is evaluated by the symmetric join engine to:
```
(Table (Key1 (List 3)) (Key2 (List 3)))
```

#### Volcano Engine (provided)

The last of the engines in the pipeline is the Volcano engine. This engine processes the remainder of the operators following the Volcano-model and outputs the final result of the query as a `(Table ...)` expression.

## Source Tree Overview

* `CoordinatorEngine/Source/CoordinatorEngine{.cpp|.hpp}`: Coordinator engine source code

* `VolcanoEngine/Source/VolcanoEngine{.cpp|.hpp}`: Volcano engine source code
* `SymmetricJoinEngine/Source/SymmetricJoinEngine{.cpp|.hpp}`: template for the Symmetric Join engine (to be implemented)
* `EagerLoaderEngine/Source/EagerLoaderEngine{.cpp|.hpp}`: template for the eagerly-loading engine (to be implemented)
* `LazyLoaderEngine/Source/LazyLoaderEngine{.cpp|.hpp}`: template for the lazily-loading engine (to be implemented)
* `Common/Utilities.hpp`: empty, it is encouraged to add utility functions common to all engines
* `Tests/Tests.cpp`: basic tests, do not modify
* `Tests/DataSources.hpp`: this is where you should set the info for your data sources
* `Tests/AdditionalTests.hpp`: empty, it is encouraged to add more tests here
* `Tests/TestQueries.hpp`: template for the two queries to implement
* `Data/`: empty, to upload example files (if needed) for testing data sources

## Setup Instructions

Log in to your favorite vertex lab machine and run the instructions there (you are, of course, free to work through the assignment on your own machine but the instructions are written for and tested on one of the vertex machines).

### Cloning

To get started, simply clone your Github repository: `git clone ${your repository url}`. Throughout the instructions, I will assume that your clone is located in `~/Projects/DPS-Coursework-2024`. If you clone it somewhere else, you, of course, have to adapt the instructions.

### Downloading the container

While we built the environment as a docker container, CSG limits the use of docker on lab machines (for good reason). However, the image can be downloaded and run using singularity. As the image is fairly big, you may not want to keep it in your home directory but use the /data directory (note that this is machine-local and not backed up, so do not keep your important data there). Here is how you download the image:

```Bash
mkdir -p /data/$USER/m2
mkdir /data/$USER/cmake-downloads
cd /data/$USER
/vol/linux/apps/singularity/bin/singularity pull -F docker://ghcr.io/little-big-h/dps-docker-image:main
```

### Entering the container

By default, Singularity mounts virtually every directory into the container. To prevent that from happening, we want to disable that and only selectively mount what is required.

```Bash
/vol/linux/apps/singularity/bin/singularity shell -e -H /home --pwd /home --no-home --no-mount $PWD  -B $HOME/Projects/DPS-Coursework-2024:/home/DPS-Coursework-2024,/data/$USER/m2/:/home/.m2,/data/$USER/cmake-downloads:/home/.cmake-downloads,$HOME/.ssh/authorized_keys:/home/.ssh/authorized_keys,$HOME/.ssh/id_rsa:/home/.ssh/id_rsa /data/$USER/dps-docker-image_main.sif
```

### Compilation

#### Debug Build (on a "properly configured" machine)

```Bash
cd /home/DPS-Coursework-2024
mkdir build
cd build
cmake -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Debug ..
cmake --build .
```

#### Debug Build (on a lab machine)

```Bash
cd /home/DPS-Coursework-2024
mkdir build
cd build
cmake -DCMAKE_CXX_COMPILER=clang++-14 -DCMAKE_BUILD_TYPE=Debug  -DCMAKE_CXX_FLAGS=-stdlib=libstdc++ ..
cmake --build .
```

#### Release Build

Switch to a Release build by running:

```Bash
cmake -DCMAKE_BUILD_TYPE=Release .
```

Then, rebuild the project:

```Bash
cmake --build .
```

### Tests

##### Running code without Coordinator or Loaders engines

```Bash
./Tests --library SymmetricJoinEngine/libSymmetricJoinEngine.so\
        --library VolcanoEngine/libVolcanoEngine.so
```

All tests should succeed and the output look like this:
```other
===============================================================================
All tests passed (86 assertions in 7 test cases)
```

##### Testing the Symmetric Join engine only (with the Coordinator engine)

```Bash
./Tests --coordinator CoordinatorEngine/libCoordinatorEngine.so\
        --library SymmetricJoinEngine/libSymmetricJoinEngine.so\
        --library VolcanoEngine/libVolcanoEngine.so
```

Some tests fail until the Symmetric Join engine is implemented correctly:
```other
===============================================================================
test cases:  7 |  5 passed |  2 failed
assertions: 86 | 48 passed | 38 failed
```

##### Testing the loader engines only (without Coordinator or Join engines):


```Bash
./Tests --library EagerLoaderEngine/libEagerLoaderEngine.so\
        --library LazyLoaderEngine/libLazyLoaderEngine.so\
        --library VolcanoEngine/libVolcanoEngine.so
```

Before setting the data source information, all tests should initially succeed and the output look the same as without the loaders:
```other
===============================================================================
All tests passed (86 assertions in 7 test cases)
```

Once the data source information is set in `Tests/DataSources.hpp` (see in [Setting the example data for each source](#setting-the-example-data-for-each-source)) and the code recompiled, more tests will trigger, which fail until both loader engines are implemented correctly:
```other
===============================================================================
test cases:  7 |  5 passed | 2 failed
assertions: 94 | 92 passed | 2 failed
```

Each loader can be tested separately by removing the other loader from the command line and clearing the other loader's data source path from the header file.

Once information for both data sources is set and both loader engines are implemented correctly, all tests should succeed and the output should look like this:
```other
===============================================================================
All tests passed (100 assertions in 7 test cases)
```

##### Testing the full pipeline

```Bash
./Tests --coordinator CoordinatorEngine/libCoordinatorEngine.so\
        --library EagerLoaderEngine/libEagerLoaderEngine.so\
        --library LazyLoaderEngine/libLazyLoaderEngine.so\
        --library SymmetricJoinEngine/libSymmetricJoinEngine.so\
        --library VolcanoEngine/libVolcanoEngine.so
```

Some tests fail until all three engines are implemented correctly. Assuming the info in `Tests/DataSources.hpp` has been set, the output should initially look like this:
```other
===============================================================================
test cases:  7 |  3 passed |  4 failed
assertions: 94 | 54 passed | 40 failed
```

Once all the engines are implemented correctly, all the tests should succeed and the output should look like this:
```other
===============================================================================
All tests passed (100 assertions in 7 test cases)
```

## Tasks

### 1. Implementing the Hash Join Engine

You shall implement an engine that processes Join operators from the input query but leaves the rest of the query unevaluated. The engine shall be implemented stateless and the join operator shall be implemented as a symmetric hash-join.

#### Stateless engine

The symmetric join engine shall be stateless, i.e., **no engine-managed states such as members of the engine class or any static variables**. Such an approach to operator design allows the system to process multiple queries concurrently (actual parallelization is out of the scope of this coursework, though).

However, the hash join engine requires some state-keeping due to the coordinator engine splitting the inputs into batches and vectorizing the execution, as seen in the [Coordinator Engine](#coordinator-engine-provided) section. Those states, instead of being _engine-managed_, are _system-managed_; to keep track of states between the iterations of the engine evaluation, `(State ...)` expressions are allowed to be stored as part of the output expression with the following rules:
* States are stored using an operator Let of the form `(Let (State ...) (Table ...))`
* A Let expression wrapping is allowed as the output of the join engine instead of the stateless expression `(Table ...)`
* The Coordinator engine will manage to pass back the same state to the next iteration's input expression

For example, the join engine receives this query at the first iteration:
```
(Top (Join (Table ...) (Table ...) (Where (Equal Key1 key2))) Price 10)
```

shall be evaluated by the symmetric join engine (to keep track of states X and Y) to:
```
(Let (State (X 12) (Y 15) ...) (Table ...))
```

At the second iteration, the Coordinator engine passes the following query to evaluate:
```
(Let (State (X 12) (Y 15) ...) (Top (Join (Table ...) (Table ...) (Where (Equal Key1 key2))) Price 10))
```

There are examples of C++ code for creating/retrieving states in Appendix 1.

#### Symmetric (i.e. Pipelining) Hash-Join

The coordinator engine does **not** guarantee to send all the batches for the build-side relation first and then all the batches for the probe-side relation; they are sent to the join engine for processing in any order (whenever they are ready). This behaviour is simulated in this implementation of the Coordinator engine for this coursework by alternating between sending build-side batches and probe-side batches. For example, the join engine could receive the following (vectorized) queries:
```
(Join (Table (Key1 (List 1 2 3)))	(Table (Key2 (List ))) 	 	(Where (Equal Key1 Key2)))
(Join (Table (Key1 (List )))		(Table (Key2 (List 5 5 3)))	(Where (Equal Key1 Key2)))
(Join (Table (Key1 (List 4 5)))		(Table (Key2 (List ))) 	 	(Where (Equal Key1 Key2)))
```

They shall be evaluated by the symmetric join engine to:
```
(Table (Key1 (List )) 		(Key2 (List )))
(Table (Key1 (List 3))		(Key2 (List 3)))
(Table (Key1 (List 5 5))	(Key2 (List 5 5)))
```

A classic hash-based join, even with state-keeping, which only builds on the inner join and probes with the outer join, would fail to process the correct output. To support such a case of vectorization, the join operator shall be implemented as a hash-based symmetric join.

The definition of a Symmetric Hash-Join in the [original paper](https://link.springer.com/content/pdf/10.1007/BF01277522.pdf) (coined, then, as a Pipelining Hash Join) is as follows: _The pipelining hash-join algorithm (see Figure [below]), aims at producing its output tuples as early as possible in the process of calculating the join, without decreasing the performance of the join operation itself. During the join process, a hash-table for both operands is built. The join process consists of only one phase. As a tuple comes in, it is first hashed and used to probe that part of the hash-table of the other operand that has already been constructed. If a match is found, a result tuple is formed. Finally, the tuple is inserted in the hash-table of its own operand. When the last tuple of one of the operands is processed, the join process can stop building a hash-table for the other operand, because this hash-table will not be used any more. Keeping this last feature in mind, it is easy to see that the pipelining hash-join degenerates to a simple hash-join when one operand is available to the join process entirely, before the first tuple of the other operand arrives. The pipelining hash-join algorithm is symmetric in its operands._

![Overview](pipelining-hash-join.png)

In comparison with the original implementation, one difference in your implementation is that each iteration consumes a batch of tuples and not only a single tuple (as in the example above). At each iteration, both batches, from the inner and outer relations, are built in separate hash-tables and then each hash-table is probed by all the tuples in, respectively, the outer and inner relations. The output of the join after each of these iterations shall be the union of the hit tuples from both probe operations. The output is returned as a single Table expression `(Table (Column1 ...) ... (ColumnN ...))` (with N being the total of columns from both side relations).

The Join operator shall be implemented in `SymmetricJoinEngine/Source/SymmetricJoinEngine.cpp`.

**Implement only in this file! You must not create any new source/header files in the repository!**

**No external libraries or headers are allowed. You must not use any templates beyond `vector`, `array`, `tuple`, `pair`, `function` and `variant`. No other containers, no algorithms. You are allowed to use any function from the c standard library.**

### 2. Implementing Two Data Loaders

You shall implement two data loader engines, each for a different data source type. One engine lazily loads the data (i.e., only the requested rows), while the other is eager (i.e., always loading all the data first). The choice of data sources shall be relevant to the lazy/eager property of the engine, as well as the possibility, at least to some extent, to implement [predicate pushdown for the lazily-loaded engine](#implementing-the-lazily-loading-engine).

The two engine codes shall be implemented in the following two files:
* `EagerLoaderEngine/Source/EagerLoaderEngine.cpp`
* `LazyLoaderEngine/Source/LazyLoaderEngine.cpp`

**Implement only in those files! You must not create any new source/header files for engine code in the repository!**

In addition, you are allowed to add third-party libraries using *FetchContent* or *ExternalProject* directives in the following CMakeLists.txt:
* `EagerLoaderEngine/CMakeLists.txt`
* `LazyLoaderEngine/CMakeLists.txt`

or a snapshot of a third-party library's repository (ideally a release/tagged version with the version specified in the folder name) in the following directories:
* `EagerLoaderEngine/dependencies`
* `LazyLoaderEngine/dependencies`

See Appendix 2 for examples of third-party library integrations.

**There is no restriction on using external libraries/headers/functions to implement loader engines. However, those external libraries must be tested to compile and execute correctly on the dps-docker-image container.**

Feel free to ask us for help with integrating third-party libraries. On a case-by-case basis, we might consider updating the container image with additional packages that are dependencies required for your integration (if there is no reasonable alternative).

#### Choosing Data Sources

Here is a list of example data sources for suggestions to choose from for your two choices. You can pick the sources from this list or come up with your own original idea for one or the two data sources. Challenge/Originality will be rewarded with bonus points. The choice of data sources must be validated with Holger by Monday, 11 November.

```
ORC		XLS		SQLite
Iceberg		Perf		xArray
Hudi		Rest		AppleHealth
HTML		GitHub		MS Graph
```

#### Setting the Example Data for Each Source

You shall create one example data (file or url) for each data source. Files must be uploaded to your repository's `Data/` folder (200MB maximum for the two examples). Filepaths or urls must be set for the Tests execution in the file `Tests/DataSources.hpp`. In addition, the list of all the column names to be loaded for each data source must be set in the same file. Once those values are set and the code is recompiled, more tests will trigger during the execution of the `Tests` program.

#### Setting Example Queries

You shall create at least two queries that exploit the data sources. Each query should contain a Join operator and use data from both sources. At least one of these queries should demonstrate a predicate pushdown (see [Implementing the lazily-loading engine](#implementing-the-lazily-loading-engine)). The queries must be added as tests in `Tests\TestQueries.hpp` (replacing the two blank tests in the file).

While BOSS has engines supporting all of SQL (not included in the code you receive), we simplified things a bit. For the class of queries we consider in the coursework, we restrict ourselves to four operators:

* Equi-Joins: `(Join (Table ...) (Table ...) (Where (Equal X Y)))`
* Project: `(Project (Table ...) (As OutAttr InAttr) (As ...) ...)`
	* supporting for `InAttr` arithmetic operators: `(Plus|Minus|Multiply|Divide X Y)`
* Select: `(Select (Table ...) (Where (Equal|Greater|And|Or X Y))))`
* Top-N: `(Top (Table ...) Attribute N)`

#### Implementing the eagerly-loading engine

This engine shall evaluate an operator of the form `(GetColumnsRanged path (List Column1 ... ColumnN) rowStart rowEnd)` which (eagerly) loads data from `path` and retrieves the data from N columns named `Column1`, ..., `ColumnN` data and only the subset of row indexes `rowStart` to `rowEnd` (included).

If `path` is not a supported url or file, the operator is not evaluated and the query is returned unchanged. Otherwise, the output is the expression `(Table (Column1 (List a b c ...)) ... (ColumnN (List ... x y z)))`. a, b, c, ..., x, y, z are values of the types relevant for the requested columns and can be any numerical types supported by BOSS Expressions: int32_t, int64_t, float_t, double_t.

#### Implementing the lazily-loading engine

This engine implementation follows the same specs as the eagerly-loading engine with only these differences:
* `path` is not fully loaded into the main memory at the first call. Instead, only a minimal subset of the data must be loaded according to the requested indexes `rowStart` to `rowEnd` and to the smallest batching unit allowed by the data source (e.g., block size or any other minimum batch size allowed by the format)
* In addition to the GetColumnsRanged operator, the engine must support predicate pushdown, i.e., handle cases such as `(Select (GetColumnsRanged ...) (Greater ColumnX Y))` as a single operator to evaluate

The predicate pushdown shall be implemented such that the filter in the predicate is used to minimize (to the extent possible) the loading of the data from the source into main memory. If the data source allows the passing of a query or a filter through the API to retrieve data, this shall be exploited for the implementation of the predicate pushdown. In other cases, metadata information might be exploited: for example, when range information is available in a filetype's block metadata, some data blocks can be entirely skipped.

### 3. Report Document

You need to provide a brief report (300 words or less) describing your design choices and implementation challenges for each of the three engines. The report must be uploaded to the repository as the `Discussion.md` file.

## The marks are distributed as follows

* Quality of the report: 10%
* Clean code with appropriate documentation: 10%
* Reasonable performance (no silly performance bugs, unnecessary function pointers, etc.): 10%

* Symmetric Join engine
	* correct and leak-free implementation (+ no external libs, stateless): 20%
	* Bonus: impress us with a cool algorithm or optimization (talk to Holger if you want to assess an idea)

* Loader engines
	* provided one example data source for each loader: 5%
	* provided two queries which both include joining data from the two sources: 5%
	* correct and leak-free implementation of the eagerly-loading engine: 15%
	* correct and leak-free implementation of the lazily-loading engine (including predicate pushdown): 25%
	* Bonus: challenging/original choice of data sources

* Bonus: implementation of extra tests (in `Tests/AdditionalTests.hpp`)
* Bonus: implementation of well-designed utility functions or library for facilitating expression manipulation (in `Common/Utilities.hpp`)

## Deadlines

* Monday, 11 November: each group send a private message to me with the group composition and choice of data sources
* Wednesday, 27 November: final submission of code and report

## Appendix 1: Examples of Code to Manipulate Expressions

The following C++ code snippets are useful examples for implementing the tasks in this coursework. More examples of code for the usage of BOSS expressions can be found in `VolcanoEngine/Source/VolcanoEngine.cpp`, `CoordinatorEngine/Source/CoordinatorEngine.cpp` and `Tests/Tests.cpp`.

#### Parse a predicate 

* Example: `(Where (Equal Key1 Key2))`

```C++
// in:
auto whereExpr = "Where"_("Equal"_("Key1"_, "Key2"_));
// 1. Access the inner expression (assuming Where always has a single argument)
auto args = std::move(whereExpr).getDynamicArguments();
auto predicateExpr = std::move(args.at(0));
// 2. Convert Expression to ComplexExpression
auto predicate = boss::get<ComplexExpression>(std::move(predicateExpr));
// 3. Destructive decomposition to extract the arguments
// (dynamic only, spans are ignored)
auto [head, unused_, dynamics, spans] = std::move(predicate).decompose();
if(head == "Equal"_) {
  auto dynIt = std::move_iterator(dynamics.begin());
  auto leftSymbol = get<Symbol>(std::move(*dynIt++));
  auto rightSymbol = get<Symbol>(std::move(*dynIt++));
  // Now, deal with those symbols
  // ...
}
// The access was destructive: 
// whereExpr/predicateExpr/predicate should not be used anymore
```

#### Traversing a Table expression

* Example: `(Table (Column1 (List 1 2 3)) (Column2 (List 4 5 6)))`

###### Decomposition/Recomposition & non-destructive access to data

```C++
auto relation = "Table"_("Column1"_("List"_(1, 2, 3)), "Column2"_("List"_(4, 5, 6)));
// Alternatively for using spans:
// auto relation = "Table"_("Column1"_("List"_(boss::Span{vector<int32_t>{1, 2, 3}})),
//                          "Column2"_("List"_(boss::Span{vector<int32_t>{4, 5, 6}})));
// 1. Decompose the Table expression to get columns (as dynamic arguments)
auto [head, unused_, columns, unused1_] = std::move(relation).decompose();
auto& column = get<ComplexExpression>(columns[0]);
// 2. Decompose the 1st column expression to get the List (single dynamic argument)
auto [colHead, colUnused_, colDynamics, colUnused1_] = std::move(column).decompose();
auto& list = get<ComplexExpression>(colDynamics[0]);
// 3. Decompose the List expression (which can have dynamic or span arguments)
auto [listHead, listUnused_, dynamics, spans] = std::move(list).decompose();
// Traverse the dynamic arguments
// Note the const&: read-only (non-destructive) access to the arguments
for(auto const& arg : dynamics) {
  visit(
      [](auto const& typedArgument) {
        using ArgumentType = std::decay_t<decltype(typedArgument)>;
        // Handle argument as the specific type
        // ...
      },
      arg);
}
// Traverse the span arguments (for the example above, spans are empty)
for(auto const& span : spans) {
  // Note the const&: read-only access to the span data
  visit(
      [](auto const& typedSpan) {
        using SpanType = std::decay_t<decltype(typedSpan)>;
        using ElementType = typename SpanType::element_type;
        if constexpr(std::is_same_v<ElementType, int32_t> ||
                     std::is_same_v<ElementType, float_t> ||
                     std::is_same_v<ElementType, int64_t> ||
                     std::is_same_v<ElementType, double_t>) {
          // Handle span as the specific type
          // Each span contains multiple values
          auto cArrayPointer = typedSpan.begin();
          auto size = typedSpan.size();
          // ...
        }
      },
      span);
}
// 4. Recompose the list expression
list = ComplexExpression(std::move(listHead), {}, std::move(dynamics), std::move(spans));
// 5. Recompose the column expression
column = ComplexExpression(std::move(colHead), {}, std::move(colDynamics), {});
// 6. Recompose the table expression
relation = ComplexExpression(std::move(head), {}, std::move(columns), {});
// The access was destructive but the expression was reconstructed:
// relation/column/list can be accessed again
```

###### Decomposition only & destructive access to data

```C++
auto relation = "Table"_("Column1"_("List"_(1, 2, 3)), "Column2"_("List"_(4, 5, 6)));
// Alternatively for using spans:
// auto relation = "Table"_("Column1"_("List"_(boss::Span{vector<int32_t>{1, 2, 3}})),
//                          "Column2"_("List"_(boss::Span{vector<int32_t>{4, 5, 6}})));
// 1. Decompose the Table expression to get columns (as dynamic arguments)
auto [head, unused_, columns, unused1_] = std::move(relation).decompose();
auto column = get<ComplexExpression>(std::move(columns[0]));
// 2. Decompose the 1st column expression to get the List (single dynamic argument)
auto [colHead, colUnused_, colDynamics, colUnused1_] = std::move(column).decompose();
auto list = get<ComplexExpression>(std::move(colDynamics[0]));
// 3. Decompose the List expression (which can have dynamic or span arguments)
auto [listHead, listUnused_, dynamics, spans] = std::move(list).decompose();
// Traverse the dynamic arguments
for(auto&& arg : dynamics) {
  visit(
      [](auto&& typedArgument) {
        using ArgumentType = std::decay_t<decltype(typedArgument)>;
        // Handle argument as the specific type
        // ...
      },
      std::move(arg));
}
// Traverse the span arguments (for the example above, spans are empty)
for(auto&& span : spans) {
  // Note the &&: this is a destructive read from the span data
  // The span release the ownership using the swap() function
  visit(
      [&span](auto&& typedSpan) {
        using ElementType = typename std::decay_t<decltype(typedSpan)>::element_type;
        if constexpr(std::is_same_v<ElementType, int32_t> ||
                     std::is_same_v<ElementType, float_t> ||
                     std::is_same_v<ElementType, int64_t> ||
                     std::is_same_v<ElementType, double_t>) {
          auto [begin, end, destructor, payload] =
              typedSpan.swap(nullptr, nullptr, {}, nullptr);
          // Data will stay alive until destructor(payload) is called
		  // or until begin, end, destructor, payload are swapped back to a Span:
          typedSpan.swap(begin, end, std::move(destructor), std::move(payload));
          // This typedSpan would have to be moved to a new expression
          // to not get out of scope (and the data released)
        }
      },
      std::move(span));
}
// Because the access to the data was destructive,
// there is no point to recompose the expression
// relation/column/list should not be used anymore
```

#### Get/Set state

* Example setting (X 12) to (State ...)

```C++
auto state = "State"_("A"_(0), "B"_(1)); // this is the current state
// Now, we want to add a new property
// (which might or might not already exist in the state)
auto propertyName = "X"_;
Expression propertyValue = 12; // it could be any other supported type, 
                               // or a complex expression (e.g., with spans)
// 1. Decompose the state
auto [head, unused_, dynamics, unused2_] = std::move(state).decompose();
// 2. Search for the property
auto argIt = std::find_if(dynamics.begin(), dynamics.end(), [&propertyName](auto& arg) {
  return visit(
      boss::utilities::overload(
          [&propertyName](ComplexExpression& cexpr) { return cexpr.getHead() == propertyName; },
          [](auto&) { return false; }),
      arg);
});
if(argIt == dynamics.end()) {
  // 3A. If the property did not exist yet, add it
  ExpressionArguments args{};
  args.emplace_back(std::move(propertyValue));
  dynamics.emplace_back(ComplexExpression{Symbol(propertyName), {}, std::move(args), {}});
} else {
  // 3B. If the property already exist, replace it
  auto& arg = get<ComplexExpression>(*argIt);
  ExpressionArguments args{};
  args.emplace_back(std::move(propertyValue));
  arg = ComplexExpression{std::move(arg.getHead()), {}, std::move(args), {}};
}
// 4. Recompose the state
state = ComplexExpression{std::move(head), {}, std::move(dynamics), {}};
```

#### Wrapping Table expression with a state using a "Let" operator

```C++
// This is the output from evaluating the query in your engine
auto output = "Table"_("Column1"_("List"_(1, 2, 3)), "Column2"_("List"_(4, 5, 6)));
// This is the new state you want to save
auto state = "State"_("A"_(0), "B"_(1));
// Here is the expression you will return from the engine:
auto wrappedOutput = "Let"_(std::move(state), std::move(output));

// At the next iteration, you will receive a new query that is wrapped with the state
auto input = "Let"_("State"_("A"_(0), "B"_(1)),
                    "Join"_("Table"_("Key1"_("List"_(4, 5))), "Table"_("Key2"_("List"_())),
                            "Where"_("Equal"_("Key1"_, "Key2"_))));
// You can extract back the state from the expression
if(input.getHead().getName() == "Let") {
  auto args = std::move(input).getDynamicArguments();
  auto letExpr = get<boss::ComplexExpression>(std::move(args.at(0)));
  if(letExpr.getHead().getName() == "State") {
    auto state = std::move(letExpr);
    auto inputQuery = std::move(args.at(1));
    // Now, you can evaluate 'inputQuery' and use 'state' as the (State ...) expression
	// ...
  }
}
```

#### Converting custom structure to Span, reading back from Span

###### Using a Span<int64_t> to hold a int64_t* buffer

```C++
// Here is an example buffer allocated by the engine directly as a span:
auto span = boss::Span(std::vector<int64_t>(1000));
auto* buffer = span.begin();
auto length = span.size();
// Then, this span can be wrapped into a property expression to store into the State
auto propertyOut = "Buffer"_(std::move(span));
auto state = "State"_(std::move(propertyOut));

// At the next iteration, the buffer can be extracted again from the property
auto properties = std::move(state).getDynamicArguments();
auto propertyIn = get<ComplexExpression>(std::move(properties.at(0)));
if(propertyIn.getHead().getName() == "Buffer") {
  auto [prop0Head, unused1_, unused2_, prop0Spans] = std::move(propertyIn).decompose();
  auto spanIn = get<boss::Span<int64_t>>(std::move(prop0Spans.at(0)));
  auto* bufferIn = spanIn.begin();
  auto lengthIn = spanIn.size();
  // bufferIn will stay alive during the lifetime of spanIn
  // Store again spanIn to the output state to avoid the buffer to be released
}
```

###### Using a Span<int8_t> to hold a custom class EngineData*

```C++
class EngineData {};
// Here is an example of custom data allocated by the engine:
auto* data = new EngineData{};
// This can be wrapped into a span as follow:
void* payload = data; // the payload is the same as the actual data
auto destructor = [](void* ptr) { delete[] reinterpret_cast<EngineData*>(ptr); };
auto span = boss::Span<int8_t>(reinterpret_cast<int8_t*>(data), sizeof(EngineData),
                               std::move(destructor), payload);
// Then, this span can be wrapped into a property expression to store into the State
auto propertyOut = "EngineData"_(std::move(span));
auto state = "State"_(std::move(propertyOut));

// At the next iteration, the engine data can be extracted again from the property
auto properties = std::move(state).getDynamicArguments();
auto propertyIn = get<ComplexExpression>(std::move(properties.at(0)));
if(propertyIn.getHead().getName() == "EngineData") {
  auto [prop0Head, unused1_, unused2_, prop0Spans] = std::move(propertyIn).decompose();
  auto span = get<boss::Span<int8_t>>(std::move(prop0Spans.at(0)));
  auto [begin, end, destructor, payload] = span.swap(nullptr, nullptr, {}, nullptr);
  assert((end - begin) == sizeof(EngineData));
  auto* dataIn = reinterpret_cast<EngineData*>(begin);
  // The engine data will stay alive until destructor(payload) is called
  // or until begin, end, destructor, payload are swapped back to a Span:
  span.swap(begin, end, std::move(destructor), std::move(payload));
  // This span would have to be stored again in the output state
  // for the data to not get released
}
```

## Appendix 2: Third-Party Library Integration

#### Using ExternalProject directive in CMakeLists.txt

Assuming you want to add a public repo to the EagerLoaderEngine (but it works the same for the lazyLoaderEngine with a few modifications to the cmake code):

```CMake
# This is needed to allow the usage of ExternalProject_Add
include(ExternalProject)

# This can be used to add directly the snapshot of a public repo
# (if they release versions)
ExternalProject_Add([libraryName]
  URL [releasedSnapshotUrl]
  DOWNLOAD_DIR $ENV{HOME}/.cmake-downloads/${CMAKE_PROJECT_NAME}
  CMAKE_ARGS -DCMAKE_INSTALL_PREFIX=${EagerLoaderEngine_BINARY_DIR}/deps
             -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
			 -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
			 -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}
			 -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
			 -DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}
  )

# Alternatively, it can be set directly to a git url and branch/tag with:
ExternalProject_Add([libraryName]
  GIT_REPOSITORY [gitUrl]
  GIT_TAG [branchOrTag]
  GIT_SHALLOW ON
  DOWNLOAD_DIR $ENV{HOME}/.cmake-downloads/${CMAKE_PROJECT_NAME}
  CMAKE_ARGS -DCMAKE_INSTALL_PREFIX=${EagerLoaderEngine_BINARY_DIR}/deps
             -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
			 -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
			 -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}
			 -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
			 -DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}
  )

# Then, usually it is enough to add the dependency to the engine
# (but better to follow any more specific instructions in the library's documentation)
add_dependencies(EagerLoaderEngine [libraryName])
```

#### Using FetchContent directive in CMakeLists.txt

If the third-party library recommends in their documentation to use FetchContent instead, it is usually done with the following:

```CMake
# This is needed to allow the usage of FetchContent
include(FetchContent)

# It usually can be set directly to a git url and branch/tag with:
if(NOT TARGET [libraryName])
  FetchContent_Declare([libraryName]
    GIT_REPOSITORY [gitUrl]
    GIT_TAG [branchOrTag]
  )
  FetchContent_MakeAvailable([libraryName])
endif()

# Then, it is usually enough to add the dependency to the engine
# (but better to follow any more specific instructions in the library's documentation)
add_dependencies(EagerLoaderEngine [libraryName])
```

#### Snapshot of the Code Source in the repository

This route is not recommended, but alternatively, you are allowed to upload a snapshot of a third-party library's repository to `EagerLoaderEngine/dependencies/[libraryName]-[version]` or `LazyLoaderEngine/dependencies/[libraryName]-[version]`.

If this snapshot contains a `CMakeLists.txt` in the library's root folder, then it can be added to EagerLoaderEngine with the following:

```CMake
add_subdirectory(dependencies/[libraryName]-[version])

include_directories(dependencies/[libraryName]-[version]/include)
link_directories(dependencies/[libraryName]-[version]/lib)

add_dependencies(EagerLoaderEngine [libraryProjectName]) # the name on the top of their CMakeLists.txt
```

If the snapshot of the library does not handle cmake (i.e., does not have a `CMakeLists.txt`), it requires to add a custom target instead. It can usually be set as follows (but should be adjusted to the specifics of that library):

```CMake
add_subdirectory(dependencies/[libraryName]-[version])

add_custom_target([libraryName] ALL
  COMMAND make # or anything that makes sense for compiling this library
)

target_include_directories(EagerLoaderEngine dependencies/[libraryName]-[version]/include)
target_link_libraries(EagerLoaderEngine dependencies/[libraryName]-[version]/lib/[libraryFile]) # the library file generated by the 'make' command

add_dependencies(EagerLoaderEngine [libraryName])
```
