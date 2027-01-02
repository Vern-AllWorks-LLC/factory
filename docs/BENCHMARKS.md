# The samples in seven languages

The nine [samples](../samples) were written again in C++, Rust, Go, Java, TypeScript and Python, and measured: what they cost to run, and roughly what they cost to write. All programs are in [benchmarks/](../benchmarks), with the script that checks and measures them.

## In short

- **Short programs start and end in 2 to 7 ms**, about as fast as in C++ and Go. Rust needs about 2 ms, Python 19 to 46, Java about 100 to 230 and TypeScript about 250 to 280, because their runtimes take that long to start.
- **With the network, waiting decides.** Factory, C++, Rust and Go are within 30 ms of each other.
- **Work on much text is slower in Factory** than in the compiled languages. Counting the words of 486 KB takes 42 ms in a native program, 4.5 times as long as in Rust, and 65 ms with `factory run`, against 152 in Python. Making a page from 5,000 lines takes 13 to 17 ms, against 6 to 7 in the compiled languages.
- **For such programs, a native one is not much faster** than `factory run`, at most by about a third: they spend their time in the library and waiting, which are the same in both. What it saves is having to install Factory.
- **For programs that compute, it is**: up to 65 times as fast as `factory run`. It takes 2 to 4 times as long as Rust, and less time than Java, TypeScript and Python, which also have to start. See [Programs that compute](#programs-that-compute).
- **Factory gets closer to Rust.** With 0.5.1, the same programs took 3 to 16 times as long, and 124 times with a large map. See [Factory and Rust](#factory-and-rust).
- **Memory is low**: 2 to 10 MB, like C++.
- **Factory code is long.** It has about twice the lines of TypeScript and Python, and as many as Go. Writing all nine takes about 10,300 tokens, against 7,500 to 9,000 in the compiled languages and Java, and 5,800 to 5,900 in Python and TypeScript.

![Run time of each sample in each language](images/run-time.svg)

![Memory, processor time, program size, threads, lines of code and tokens](images/resources.svg)

## Run time

Milliseconds from start to end:

<!-- ms -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 3.3 | 3.5 | 2.9 | 6.5 | 16.6 | 65 | 57 | 42 | 155 |
| Factory, native | 2.9 | 3.7 | 2.4 | 5.3 | 13.0 | 42 | 59 | 41 | 155 |
| C++ | 3.2 | 3.2 | 2.8 | 6.9 | 6.7 | 10.4 | 56 | 40 | 150 |
| Rust | 1.9 | 1.9 | 1.8 | 2.2 | 5.7 | 9.2 | 46 | 29 | 133 |
| Go | 3.0 | 3.0 | 3.0 | 4.6 | 5.6 | 18.4 | 49 | 34 | 137 |
| Java | 98 | 127 | 112 | 233 | 159 | 213 | 982 | 893 | 1,043 |
| TypeScript | 246 | 283 | 255 | 260 | 250 | 303 | 423 | 402 | 569 |
| Python | 19.0 | 40 | 38 | 46 | 46 | 152 | 145 | 155 | 260 |
<!-- end -->

Processor time in milliseconds. It can be more than the run time, since there are two processors:

<!-- cpu -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 2.8 | 2.9 | 2.4 | 5.9 | 15.5 | 65 | 13.8 | 19.3 | 34 |
| Factory, native | 2.5 | 2.8 | 2.1 | 5.0 | 12.4 | 41 | 15.1 | 17.6 | 33 |
| C++ | 2.8 | 3.0 | 2.4 | 6.2 | 6.3 | 11.9 | 12.9 | 13.8 | 25 |
| Rust | 1.6 | 1.6 | 1.5 | 2.0 | 5.1 | 9.2 | 2.8 | 4.2 | 9.8 |
| Go | 2.7 | 2.8 | 2.6 | 4.2 | 5.4 | 19.5 | 7.1 | 8.9 | 16.3 |
| Java | 113 | 162 | 132 | 341 | 214 | 315 | 1,012 | 926 | 1,067 |
| TypeScript | 248 | 285 | 258 | 268 | 258 | 326 | 386 | 384 | 569 |
| Python | 18.3 | 38 | 36 | 45 | 45 | 150 | 100 | 145 | 145 |
<!-- end -->

The answers of the network come from a server on the same machine, and each takes 20 ms. So the weather sample cannot take less than 40 ms, the headlines 20, and the link checker 120.

## Memory

Peak in MB:

<!-- memory -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 2.7 | 2.9 | 2.5 | 3.2 | 5.3 | 8.3 | 9.8 | 10 | 10.3 |
| Factory, native | 2.3 | 2.2 | 2.2 | 2.6 | 4.9 | 7.9 | 9.3 | 9.4 | 9.6 |
| C++ | 3.2 | 3.2 | 3.2 | 4.1 | 3.8 | 4 | 10.5 | 10.4 | 10.7 |
| Rust | 1.9 | 2 | 1.9 | 2.2 | 2.6 | 2.9 | 3.2 | 3.3 | 3.3 |
| Go | 3.5 | 3.8 | 4.8 | 6.6 | 7.7 | 10.1 | 11.5 | 12.9 | 13 |
| Java | 44 | 46 | 45 | 50 | 52 | 55 | 71 | 69 | 70 |
| TypeScript | 66 | 67 | 66 | 74 | 75 | 82 | 72 | 72 | 92 |
| Python | 8.7 | 13.7 | 13.6 | 10.9 | 12.1 | 14.1 | 21 | 24 | 23 |
<!-- end -->

## Processes, threads and system calls

Processes:

<!-- processes -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| Factory, native | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| C++ | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| Rust | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| Go | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| Java | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| TypeScript | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| Python | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
<!-- end -->

Threads, counted over the whole run and including the first:

<!-- threads -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 2 | 3 | 2 | 2 | 2 | 6 | 2 | 5 | 42 |
| Factory, native | 2 | 3 | 2 | 2 | 2 | 6 | 2 | 5 | 42 |
| C++ | 1 | 1 | 1 | 1 | 1 | 5 | 1 | 4 | 9 |
| Rust | 1 | 1 | 1 | 1 | 1 | 5 | 1 | 4 | 9 |
| Go | 4 | 5 | 4 | 4 | 4 | 4 | 6 | 6 | 6 |
| Java | 18 | 18 | 18 | 18 | 18 | 22 | 23 | 26 | 33 |
| TypeScript | 7 | 11 | 7 | 7 | 7 | 11 | 7 | 7 | 7 |
| Python | 1 | 1 | 1 | 1 | 1 | 5 | 1 | 4 | 9 |
<!-- end -->

Factory starts a thread for every task and lets eight of them work at a time, so the link checker starts 42. The other programs start eight and give them one link after the other, and Go and Node.js use the threads of their runtimes.

System calls:

<!-- calls -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 76 | 166 | 80 | 120 | 240 | 261 | 491 | 574 | 1,838 |
| Factory, native | 70 | 154 | 74 | 117 | 238 | 263 | 483 | 557 | 1,840 |
| C++ | 69 | 79 | 67 | 92 | 112 | 221 | 445 | 525 | 1,383 |
| Rust | 66 | 82 | 70 | 82 | 80 | 203 | 129 | 289 | 1,208 |
| Go | 214 | 263 | 240 | 245 | 291 | 457 | 391 | 450 | 938 |
| Java | 2,120 | 2,449 | 2,163 | 4,480 | 2,298 | 2,825 | 8,110 | 7,447 | 9,035 |
| TypeScript | 1,260 | 1,296 | 1,159 | 2,235 | 1,254 | 1,732 | 1,310 | 1,373 | 2,877 |
| Python | 407 | 871 | 870 | 842 | 775 | 1,489 | 1,778 | 2,851 | 4,112 |
<!-- end -->

## Programs that compute

The samples mostly read, write and wait. These eight computations do neither. Each language has them in one program, in [benchmarks/compute/](../benchmarks/compute):

- **Calls**: the 32nd Fibonacci number, with a function that calls itself twice
- **Loop**: the longest Collatz sequence that starts below 200,000
- **Primes**: how many there are below 2 million, with a list of truth values
- **Distance**: how many changes turn one list of 2,000 numbers into another
- **Products**: ten times the sum of the squares of a million decimal numbers
- **Map**: counting 500,000 numbers by a thousand keys
- **Keys**: a map of 100,000 different numbers
- **Sort**: 500,000 numbers

Milliseconds from start to end, with Factory 0.6.2:

<!-- compute -->
| | Calls | Loop | Primes | Distance | Products | Map | Keys | Sort |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 663 | 2,995 | 906 | 1,600 | 1,822 | 164 | 52 | 170 |
| Factory, native | 38 | 78 | 26 | 24 | 48 | 44 | 39 | 89 |
| C++ | 9.4 | 41 | 12.2 | 10.0 | 24 | 7.8 | 28 | 48 |
| Rust | 10.8 | 25 | 11.6 | 10.8 | 14.7 | 11.3 | 10.5 | 29 |
| Go | 17.4 | 55 | 10.9 | 10.4 | 57 | 13.2 | 14.5 | 71 |
| Java | 73 | 122 | 77 | 82 | 87 | 120 | 123 | 208 |
| TypeScript | 280 | 459 | 290 | 261 | 366 | 303 | 265 | 697 |
| Python | 370 | 1,892 | 262 | 1,417 | 472 | 227 | 67 | 488 |
<!-- end -->

Peak memory in MB:

<!-- compute-memory -->
| | Calls | Loop | Primes | Distance | Products | Map | Keys | Sort |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 2.6 | 3.1 | 4.7 | 2.6 | 10.5 | 3 | 6.9 | 14.3 |
| Factory, native | 2.4 | 2.4 | 4.1 | 2.4 | 9.8 | 2.4 | 6.3 | 13.7 |
| C++ | 3.3 | 3.2 | 4.7 | 3.4 | 12.4 | 3.2 | 7.5 | 7.5 |
| Rust | 1.9 | 1.9 | 3.8 | 2 | 9.4 | 2 | 5.2 | 9.6 |
| Go | 3.5 | 3.5 | 6.6 | 3.5 | 33 | 3.5 | 7.7 | 19.7 |
| Java | 42 | 42 | 44 | 42 | 50 | 58 | 58 | 50 |
| TypeScript | 72 | 72 | 88 | 72 | 87 | 73 | 79 | 100 |
| Python | 9.1 | 9.1 | 24 | 9.2 | 47 | 9.2 | 22 | 35 |
<!-- end -->

- **Starting is included.** Java needs about 70 ms of each number for that, TypeScript 250 and Python 18.
- **Factory checks more.** It stops if a number gets too large, which the others do not notice, except Python, whose numbers have no limit. It counts steps, so that a program that never ends can be stopped, and knows at each point where it is, for the report if something fails.
- **Maps in Factory keep their keys in order.** The other programs use the usual map of their language, which does not.
- **`factory run` is an interpreter** and is often slower than that of Python. For work like this, build the program.

The programs are as one would normally write them.

## Factory and Rust

How native programs have come closer to Rust, with the computations above and two of the samples. Milliseconds from start to end, and how many times as long as Rust that is:

<!-- versions -->
| | 0.5.1 | 0.6.0 | 0.6.1 | 0.6.2 | Rust |
| --- | ---: | ---: | ---: | ---: | ---: |
| Calls | 123 (12.3x) | 58 (5.8x) | 52 (5.2x) | 36 (3.6x) | 10.0 |
| Loop | 86 (3.4x) | 62 (2.4x) | 70 (2.7x) | 68 (2.7x) | 26 |
| Primes | 181 (15.8x) | 27 (2.3x) | 25 (2.2x) | 23 (2.0x) | 11.5 |
| Distance | 126 (12.8x) | 28 (2.9x) | 25 (2.6x) | 24 (2.5x) | 9.8 |
| Products | 98 (6.7x) | 45 (3.1x) | 49 (3.3x) | 48 (3.3x) | 14.7 |
| Map | 131 (12.9x) | 71 (6.9x) | 41 (4.0x) | 39 (3.8x) | 10.2 |
| Keys | 1,434 (124x) | 1,436 (124x) | 36 (3.1x) | 38 (3.3x) | 11.6 |
| Sort | 130 (4.8x) | 85 (3.1x) | 83 (3.0x) | 84 (3.1x) | 27 |
| Word count | 113 (12.1x) | 102 (10.9x) | 60 (6.4x) | 41 (4.3x) | 9.3 |
| Notes to a page | 21 (3.4x) | 22 (3.6x) | 15.4 (2.5x) | 13.0 (2.1x) | 6.2 |
<!-- end -->

Peak memory in MB:

<!-- versions-memory -->
| | 0.5.1 | 0.6.0 | 0.6.1 | 0.6.2 | Rust |
| --- | ---: | ---: | ---: | ---: | ---: |
| Calls | 2.3 | 2.4 | 2.4 | 2.4 | 1.8 |
| Loop | 2.3 | 2.4 | 2.4 | 2.4 | 1.9 |
| Primes | 34 | 4.2 | 4.1 | 4.1 | 3.8 |
| Distance | 2.5 | 2.4 | 2.3 | 2.4 | 2 |
| Products | 17.5 | 9.8 | 9.8 | 9.9 | 9.4 |
| Map | 2.4 | 2.3 | 2.4 | 2.4 | 2 |
| Keys | 5.3 | 5.3 | 6.3 | 6.3 | 5.2 |
| Sort | 25 | 13.7 | 13.7 | 13.7 | 9.6 |
| Word count | 8.9 | 8.8 | 9 | 8 | 2.9 |
| Notes to a page | 4.6 | 4.6 | 4.7 | 4.8 | 2.7 |
<!-- end -->

Differences below a fifth say little. Loop, for one, is the same C code in 0.6.0 and 0.6.1, and only lies elsewhere in memory.

What made the difference:

| Since | Change | Where it shows most |
| --- | --- | --- |
| 0.6.0 | Calls, and changes to lists, no longer take a detour through the runtime | Calls, Distance |
| 0.6.0 | A list keeps a number in 8 bytes and a truth value in one, instead of 16 | Primes, and the memory of Primes, Products and Sort |
| 0.6.0 | Loops look at the step limit once a round while it is far away, instead of at every step | Distance, Products, Loop |
| 0.6.1 | Large maps consist of blocks, so a new key no longer moves all entries after it | Keys |
| 0.6.1 | Maps try the last place first, and look at the start of a text before all of it | Map, Word count |
| 0.6.1 | Simple patterns such as `[a-z]+` have a path of their own, and others skip what no match can begin with | Word count |
| 0.6.1 | ASCII text is counted eight bytes at a time | Notes to a page, Word count |
| 0.6.2 | Short texts, pairs and small records take one piece of memory instead of two, from a supply that is used again | Word count, Notes to a page |
| 0.6.2 | The record of a call takes fewer instructions | Calls |

What still costs time, and is meant to stay:

- Every sum and every place in a list is checked. Rust checks places too, but sums only in debug builds.
- Steps are counted, so that a program that never ends can be stopped at a limit, always at the same step.
- The program knows where it is, and with which arguments, for the report if something fails.
- Values never change once others can see them. Lists, maps and texts count who holds them, and are copied if someone else does.

Word count is furthest behind, since it makes a text for each word, where the program in Rust only points into the file.

`benchmarks/versions.py` repeats this comparison. It was measured separately from the tables above, so the numbers differ a little.

## Size and building

Lines of code, without blank lines, comments and tests:

<!-- lines -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 43 | 43 | 22 | 57 | 50 | 53 | 183 | 108 | 64 |
| Factory, native | 43 | 43 | 22 | 57 | 50 | 53 | 183 | 108 | 64 |
| C++ | 23 | 22 | 17 | 48 | 68 | 55 | 122 | 114 | 101 |
| Rust | 33 | 29 | 14 | 54 | 58 | 39 | 104 | 96 | 69 |
| Go | 45 | 41 | 29 | 76 | 57 | 61 | 128 | 103 | 94 |
| Java | 30 | 32 | 20 | 47 | 37 | 49 | 82 | 96 | 81 |
| TypeScript | 19 | 27 | 9 | 38 | 31 | 15 | 72 | 59 | 44 |
| Python | 27 | 27 | 15 | 34 | 42 | 27 | 74 | 57 | 52 |
<!-- end -->

Every error is handled where it can happen, and there are no methods to chain. Contracts are part of the code and are counted.

Compiled programs in KB, stripped:

<!-- size -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, native | 399 | 399 | 399 | 415 | 407 | 411 | 443 | 423 | 415 |
| C++ | 95 | 19.2 | 15.0 | 156 | 23 | 52 | 200 | 116 | 116 |
| Rust | 350 | 354 | 350 | 454 | 346 | 406 | 2,626 | 2,526 | 2,490 |
| Go | 1,496 | 1,844 | 1,824 | 2,544 | 1,616 | 1,620 | 6,620 | 5,952 | 5,952 |
<!-- end -->

C++ and Factory use the libcurl of the system, and C++ also its standard library. Rust and Go bring all of that along. The other languages need their runtime installed, as does `factory run`.

Seconds to build all nine from nothing, without downloads, on two processors:

<!-- build -->
| | Factory, native | C++ | Rust | Go | Java |
| --- | ---: | ---: | ---: | ---: | ---: |
| Seconds | 5.2 | 37 | 68 | 27 | 1.8 |
<!-- end -->

Java, C++ and Rust need libraries for JSON, Rust also for random numbers, and C++ and Rust for HTTP. Factory, Go, TypeScript and Python need none.

## What they cost to write

All programs were written by Claude Opus 5.6 in one session, whose log has the tokens and the time of each batch of files. The costs are those of the output, at the [price](https://platform.claude.com/docs/en/about-claude/pricing) of $20 for a million tokens:

<!-- writing -->
| | Tokens | Seconds | Cost | Programs that needed a repair |
| --- | ---: | ---: | ---: | --- |
| Factory | 10,300 | 67 | $0.21 | 3 of 9: passwords, todo, weather |
| C++ | 9,000 | 57 | $0.18 | 2 of 9: words, page |
| Rust | 8,900 | 54 | $0.18 | 1 of 9: weather |
| Go | 7,500 | 46 | $0.15 | 0 of 9 |
| Java | 8,800 | 56 | $0.18 | 0 of 9 |
| TypeScript | 5,900 | 36 | $0.12 | 0 of 9 |
| Python | 5,800 | 36 | $0.12 | 0 of 9 |
<!-- end -->

Tokens for each program:

<!-- tokens -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory | 550 | 660 | 400 | 980 | 870 | 840 | 3,000 | 1,800 | 1,200 |
| C++ | 480 | 360 | 360 | 1,000 | 910 | 910 | 1,600 | 1,300 | 1,000 |
| Rust | 550 | 430 | 320 | 910 | 940 | 720 | 1,800 | 1,800 | 1,400 |
| Go | 490 | 400 | 300 | 770 | 760 | 670 | 1,700 | 1,200 | 1,100 |
| Java | 500 | 490 | 310 | 890 | 690 | 810 | 1,900 | 1,600 | 1,300 |
| TypeScript | 360 | 350 | 180 | 560 | 620 | 350 | 1,400 | 1,200 | 830 |
| Python | 410 | 320 | 210 | 570 | 670 | 440 | 1,300 | 990 | 880 |
<!-- end -->

These are approximations:

- A batch held the programs of one or two languages. Its tokens and seconds are divided among them by length, though languages differ in how many tokens a character takes.
- The Factory samples were made shorter for version 0.5.0. Their numbers are what the present ones would take at the same rate. As they were first written, it was about 11,100 tokens.
- The Factory samples came first, together with their design. The others had a working program to follow. This counts against Factory.
- The Factory samples also have tests, which took about 2,100 tokens more and are left out, since the other programs have none.
- Not included are reading instructions and earlier messages, running the tools, and the repairs. Repairing took about 2,200 tokens for Factory and at most 1,700 for C++.
- A repair means that the first version did not build, or did something else than the Factory sample. `factory check` found all three of Factory's before the programs ran, and the compiler the one in Rust. In C++, the word count did not build, and both programs accepted text that is not valid UTF-8, which came up when the outputs were compared.

How well other models write Factory is described in [MODELS.md](MODELS.md).

## How it was measured

<!-- setup -->
- Machine: AMD EPYC 7543P 32-Core Processor, 2 processors, Linux 6.12.0-295.el10.x86_64, a virtual server.
- Tools: factory 0.6.2; g++ (GCC) 14.4.1 20260724 (Red Hat 14.4.1-5); rustc 1.100.0 (0ef1bc386 2026-11-09) (Red Hat 1.100.0-1.el10); go version go1.27.4 (Red Hat 1.27.4-3.el10) linux/amd64; openjdk 21.0.12.1 2026-08-18 LTS; Node.js v22.23.5; 3.12.16.
- Each program ran 10 times after one run to warm up, in changing order, with nothing else running. The tables show medians.
<!-- end -->
- Before measuring, every program was given 36 inputs, right and wrong, and had to match the Factory sample in output, exit status and written files. The password generator and the game are random, so only the form of their output is checked.
- The input: 99 bottles; ten guesses; a password of 20 letters; one task added to a list of 1,000; notes of 5,000 lines; four files with 486 KB; a page with 40 links, checked eight at a time.
- Time and memory are what the system reports for each process. Processes, threads and system calls were counted with `strace` in separate runs.

What this does not show:

- These are small programs. Nothing here says how large ones behave, or programs that run for long. Java and Node.js get faster when they do.
- The programs are written as usual in each language and not tuned. A faster version is possible in every one of them.
- It was one machine, with Linux and two processors. Differences below a few milliseconds are within the noise.

This comparison has changed Factory. With 0.4.1 the word count took 1,120 ms. Version 0.4.2 stopped copying a map at every step of counting (318 ms), 0.5.0 made loops over text faster and brought regular expressions, which the sample now uses (128 ms), and 0.6.1 made maps and simple patterns faster (94 ms, and 71 in a native program). Version 0.6.2 made small texts cheaper (65 and 42 ms).
