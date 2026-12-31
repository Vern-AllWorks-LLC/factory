# The samples in seven languages

The nine [samples](../samples) were written again in C++, Rust, Go, Java, TypeScript and Python, and measured: what they cost to run, and roughly what they cost to write. All programs are in [benchmarks/](../benchmarks), with the script that checks and measures them.

## In short

- **Short programs start and end in 3 to 8 ms**, about as fast as in C++ and Go. Rust needs 2 to 3 ms, Python 21 to 46, Java from 100 and TypeScript from 260, because their runtimes take that long to start.
- **With the network, waiting decides.** Factory, C++, Rust and Go are within 25 ms of each other.
- **Work on every character is slow in Factory.** Counting the words of 486 KB takes 318 ms: 33 times as long as in Rust, and twice as long as in Python. Making a page from 5,000 lines takes 25 ms, against 6 to 8 in the compiled languages.
- **A native program is not much faster** than `factory run`, at most by a third here. It uses the same runtime. What it saves is having to install Factory.
- **Memory is low**: 2 to 10 MB, like C++, and 21 MB for the word count.
- **Factory code is the longest.** It has more than twice the lines of TypeScript and Python, and a fifth more than Go. Writing it took about 11,100 tokens for all nine, against 7,500 to 9,000 in the compiled languages and Java, and 5,800 to 5,900 in Python and TypeScript.

![Run time of each sample in each language](images/run-time.svg)

![Memory, processor time, program size, threads, lines of code and tokens](images/resources.svg)

## Run time

Milliseconds from start to end:

<!-- ms -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 3.8 | 4.9 | 3.0 | 8.2 | 25 | 318 | 59 | 43 | 158 |
| Factory, native | 3.6 | 3.9 | 2.5 | 7.6 | 21 | 227 | 59 | 45 | 157 |
| C++ | 3.6 | 3.9 | 3.2 | 6.8 | 7.4 | 11.9 | 57 | 39 | 159 |
| Rust | 1.9 | 2.0 | 2.6 | 3.2 | 6.2 | 9.7 | 47 | 30 | 135 |
| Go | 3.4 | 3.3 | 4.2 | 5.0 | 7.9 | 20 | 51 | 35 | 139 |
| Java | 103 | 142 | 120 | 261 | 170 | 236 | 1,020 | 949 | 1,092 |
| TypeScript | 261 | 298 | 269 | 284 | 276 | 322 | 464 | 433 | 633 |
| Python | 21 | 41 | 39 | 46 | 48 | 161 | 159 | 160 | 268 |
<!-- end -->

Processor time in milliseconds. It can be more than the run time, since there are two processors:

<!-- cpu -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 3.1 | 3.4 | 2.4 | 7.2 | 24 | 312 | 14.5 | 18.7 | 37 |
| Factory, native | 2.8 | 2.9 | 2.2 | 6.8 | 20 | 224 | 14.5 | 18.2 | 34 |
| C++ | 2.8 | 2.9 | 2.6 | 6.3 | 6.5 | 12.9 | 13.2 | 13.4 | 26 |
| Rust | 1.5 | 1.5 | 1.7 | 2.4 | 5.6 | 9.2 | 3.0 | 4.4 | 10.7 |
| Go | 2.7 | 2.9 | 3.2 | 4.6 | 5.9 | 20.0 | 7.2 | 8.1 | 16.6 |
| Java | 124 | 175 | 137 | 365 | 228 | 349 | 1,060 | 962 | 1,122 |
| TypeScript | 262 | 296 | 271 | 287 | 279 | 342 | 414 | 410 | 625 |
| Python | 19.2 | 38 | 37 | 42 | 46 | 156 | 108 | 148 | 147 |
<!-- end -->

The answers of the network come from a server on the same machine, and each takes 20 ms. So the weather sample cannot take less than 40 ms, the headlines 20, and the link checker 120.

## Memory

Peak in MB:

<!-- memory -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 2.4 | 2.4 | 2.4 | 2.8 | 4.8 | 21 | 9.4 | 9.5 | 9.8 |
| Factory, native | 2.3 | 2.2 | 2.2 | 2.7 | 4.6 | 21 | 9.2 | 9.3 | 9.6 |
| C++ | 3.2 | 3.1 | 3.2 | 4.1 | 3.8 | 3.9 | 10.5 | 10.4 | 10.7 |
| Rust | 2 | 2 | 1.9 | 2.2 | 2.6 | 2.9 | 3.2 | 3.3 | 3.3 |
| Go | 3.5 | 3.9 | 3.9 | 6.6 | 7.7 | 10 | 11.4 | 13 | 13 |
| Java | 44 | 46 | 45 | 50 | 52 | 55 | 71 | 69 | 70 |
| TypeScript | 66 | 67 | 66 | 74 | 75 | 82 | 72 | 72 | 92 |
| Python | 8.6 | 13.7 | 13.6 | 10.9 | 12.3 | 14.1 | 21 | 24 | 23 |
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
| Go | 5 | 5 | 5 | 4 | 5 | 5 | 6 | 6 | 6 |
| Java | 18 | 18 | 18 | 18 | 18 | 22 | 23 | 26 | 34 |
| TypeScript | 7 | 11 | 7 | 7 | 7 | 11 | 7 | 7 | 7 |
| Python | 1 | 1 | 1 | 1 | 1 | 5 | 1 | 4 | 9 |
<!-- end -->

Factory starts a thread for every task and lets eight of them work at a time, so the link checker starts 42. The other programs start eight and give them one link after the other, and Go and Node.js use the threads of their runtimes.

System calls:

<!-- calls -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 76 | 178 | 80 | 159 | 422 | 4,434 | 488 | 572 | 1,831 |
| Factory, native | 70 | 166 | 74 | 149 | 419 | 4,432 | 481 | 551 | 1,838 |
| C++ | 69 | 79 | 67 | 92 | 112 | 220 | 445 | 520 | 1,381 |
| Rust | 66 | 82 | 70 | 82 | 80 | 202 | 129 | 280 | 1,217 |
| Go | 225 | 262 | 268 | 349 | 259 | 523 | 454 | 484 | 970 |
| Java | 1,943 | 2,690 | 2,162 | 4,694 | 2,109 | 2,919 | 8,192 | 7,657 | 8,899 |
| TypeScript | 1,270 | 1,291 | 1,150 | 2,249 | 1,225 | 1,731 | 1,357 | 1,382 | 2,839 |
| Python | 407 | 871 | 870 | 842 | 775 | 1,456 | 1,778 | 2,867 | 4,754 |
<!-- end -->

## Size and building

Lines of code, without blank lines, comments and tests:

<!-- lines -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, run | 49 | 55 | 22 | 73 | 58 | 66 | 211 | 146 | 79 |
| Factory, native | 49 | 55 | 22 | 73 | 58 | 66 | 211 | 146 | 79 |
| C++ | 23 | 22 | 17 | 48 | 68 | 55 | 122 | 114 | 101 |
| Rust | 33 | 29 | 14 | 54 | 58 | 39 | 104 | 96 | 69 |
| Go | 45 | 41 | 29 | 76 | 57 | 61 | 128 | 103 | 94 |
| Java | 30 | 32 | 20 | 47 | 37 | 49 | 82 | 96 | 81 |
| TypeScript | 19 | 27 | 9 | 38 | 31 | 15 | 72 | 59 | 44 |
| Python | 27 | 27 | 15 | 34 | 42 | 27 | 74 | 57 | 52 |
<!-- end -->

Factory has one layout, which puts every argument on a line of its own when they do not fit on one. Every error is handled where it can happen, and there are no methods to chain. Contracts are part of the code and are counted.

Compiled programs in KB, stripped:

<!-- size -->
| | 99 bottles | Guess the number | Password generator | To-do list | Notes to a page | Word count | Weather | Headlines | Link checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Factory, native | 339 | 339 | 339 | 351 | 347 | 351 | 383 | 359 | 351 |
| C++ | 95 | 19.2 | 15.0 | 156 | 23 | 52 | 200 | 116 | 116 |
| Rust | 350 | 354 | 350 | 454 | 346 | 406 | 2,626 | 2,526 | 2,490 |
| Go | 1,496 | 1,844 | 1,824 | 2,544 | 1,616 | 1,620 | 6,620 | 5,952 | 5,952 |
<!-- end -->

C++ and Factory use the libcurl of the system, and C++ also its standard library. Rust and Go bring all of that along. The other languages need their runtime installed, as does `factory run`.

Seconds to build all nine from nothing, without downloads, on two processors:

<!-- build -->
| | Factory, native | C++ | Rust | Go | Java |
| --- | ---: | ---: | ---: | ---: | ---: |
| Seconds | 4.3 | 36 | 63 | 31 | 2 |
<!-- end -->

Java, C++ and Rust need libraries for JSON, Rust also for random numbers, and C++ and Rust for HTTP. Factory, Go, TypeScript and Python need none.

## What they cost to write

All programs were written by Claude Opus 5.6 in one session, whose log has the tokens and the time of each batch of files. The costs are those of the output, at the [price](https://platform.claude.com/docs/en/about-claude/pricing) of $20 for a million tokens:

<!-- writing -->
| | Tokens | Seconds | Cost | Programs that needed a repair |
| --- | ---: | ---: | ---: | --- |
| Factory | 11,100 | 72 | $0.22 | 3 of 9: passwords, todo, weather |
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
| Factory | 570 | 750 | 400 | 1,100 | 890 | 970 | 3,200 | 2,100 | 1,200 |
| C++ | 480 | 360 | 360 | 1,000 | 910 | 910 | 1,600 | 1,300 | 1,000 |
| Rust | 550 | 430 | 320 | 910 | 940 | 720 | 1,800 | 1,800 | 1,400 |
| Go | 490 | 400 | 300 | 770 | 760 | 670 | 1,700 | 1,200 | 1,100 |
| Java | 500 | 490 | 310 | 890 | 690 | 810 | 1,900 | 1,600 | 1,300 |
| TypeScript | 360 | 350 | 180 | 560 | 620 | 350 | 1,400 | 1,200 | 830 |
| Python | 410 | 320 | 210 | 570 | 670 | 440 | 1,300 | 990 | 880 |
<!-- end -->

These are approximations:

- A batch held the programs of one or two languages. Its tokens and seconds are divided among them by length, though languages differ in how many tokens a line takes.
- The Factory samples came first, together with their design. The others had a working program to follow. This counts against Factory.
- The Factory samples also have tests, which took about 2,100 tokens more and are left out, since the other programs have none.
- Not included are reading instructions and earlier messages, running the tools, and the repairs. Repairing took about 2,200 tokens for Factory and at most 1,700 for C++.
- A repair means that the first version did not build, or did something else than the Factory sample. `factory check` found all three of Factory's before the programs ran, and the compiler the one in Rust. In C++, the word count did not build, and both programs accepted text that is not valid UTF-8, which came up when the outputs were compared.

How well other models write Factory is described in [MODELS.md](MODELS.md).

## How it was measured

<!-- setup -->
- Machine: AMD EPYC 7543P 32-Core Processor, 2 processors, Linux 6.12.0-295.el10.x86_64, a virtual server.
- Tools: factory 0.4.2; g++ (GCC) 14.4.1 20260724 (Red Hat 14.4.1-5); rustc 1.100.0 (0ef1bc386 2026-11-09) (Red Hat 1.100.0-1.el10); go version go1.27.4 (Red Hat 1.27.4-3.el10) linux/amd64; openjdk 21.0.12.1 2026-08-18 LTS; Node.js v22.23.5; 3.12.16.
- Each program ran 10 times after one run to warm up, in changing order, with nothing else running. The tables show medians.
<!-- end -->
- Before measuring, every program was given 36 inputs, right and wrong, and had to match the Factory sample in output, exit status and written files. The password generator and the game are random, so only the form of their output is checked.
- The input: 99 bottles; ten guesses; a password of 20 letters; one task added to a list of 1,000; notes of 5,000 lines; four files with 486 KB; a page with 40 links, checked eight at a time.
- Time and memory are what the system reports for each process. Processes, threads and system calls were counted with `strace` in separate runs.

What this does not show:

- These are small programs. Nothing here says how large ones behave, or programs that run for long. Java and Node.js get faster when they do.
- The programs are written as usual in each language and not tuned. A faster version is possible in every one of them.
- It was one machine, with Linux and two processors. Differences below a few milliseconds are within the noise.

The first measurement for this page found that counting in a map was slow in Factory, since every step copied the map. That was fixed in 0.4.2, and the word count became 3.5 times as fast. The numbers here are from after the fix.
