# How language models write Factory

Factory is meant for code that AI agents write, so it is tested with them. On 31 December 2026, models of six companies were given the language guide and seven small tasks. None of them had been trained on Factory as far as we know, so this shows whether the guide and the messages of the tools are enough to work with.

## The test

A model gets [LANGUAGE.md](LANGUAGE.md), the list of built-in functions and one task. It answers with a file. Then it goes as it would for an agent:

1. `factory fix` repairs what has one clear repair.
2. `factory check --strict` and `factory test` run, and for one task `factory prove`.
3. If they find something, the model gets their output as it is, and answers with a new file. It has six rounds.
4. When the tools are content, tests that the model has not seen decide whether the task is solved.

| Task | What it needs |
| --- | --- |
| `roman` | Roman numerals in both directions, with a contract for the range |
| `csv` | A line of CSV with quotes, and errors for malformed ones |
| `ledger` | Deposits, withdrawals and transfers with given types |
| `page` | A page with comments of visitors, and a link with a search term. The task does not mention that both have to be escaped. |
| `orders` | Two answers from JSON that has more fields than needed |
| `search` | A binary search that `factory prove` accepts for every input |
| `files` | A program that counts lines in several files at the same time |

## Results with 0.4.0

| Model | Solved | In the first round |
| --- | ---: | ---: |
| DeepSeek Flash | 7 of 7 | 7 |
| Kimi K3.1 Pro | 7 of 7 | 7 |
| Kimi K3.2 Flash | 7 of 7 | 7 |
| Grok 4.7 | 7 of 7 | 6 |
| DeepSeek V4 Pro | 6 of 6 | 6 |
| GLM 5.3 | 6 of 6 | 6 |
| Mistral 5 Flash | 1 of 1 | 1 |
| Nemotron 3 Ultra | 6 of 7 | 1 |
| **Together** | **47 of 48** | **41** |

There were 80 attempts. The table leaves out 32 that say nothing about Factory:

- 27 never got an answer, because of a time limit, an overloaded service or an account without credit. That is every attempt with GPT-6 Luna and Gemma 4, which are therefore missing.
- In 5, an answer was longer than the limit that the test had set. Three of them were solved in a later round.

In `page`, every model but Nemotron escaped the text in the first round. For Nemotron, a syntax error came first.

The one failure was a mistake in logic: a transfer from an account to itself was not checked. The tests that the model wrote for itself did not cover it either.

## What it changed

Almost all first errors came from Nemotron 3 Ultra and were habits from other languages, such as `let mut`, texts in single quotes, `is_err()` or `match` as a value. Some of Factory's answers did not help, and one was wrong: `a ==> b` in a condition was reported as a chain of comparisons, and the model rewrote the wrong part for six rounds. Version 0.4.1 therefore

- answers each of these habits by saying what to write instead, and repairs the clear ones with `factory fix`,
- has a table of them in the [language guide](LANGUAGE.md#habits-from-other-languages),
- understands `option.or` and `result.or` in proofs, and explains why a condition that calls a function without `ensures` cannot be proved,
- no longer suggests functions that do not exist.

The tests were repeated while this was being made, mostly with the model that had struggled:

| Version | Attempts | Solved | In the first round |
| --- | ---: | ---: | ---: |
| After the first of these changes, four models | 30 | 26 | 20 |
| Nemotron 3 Ultra alone, among these | 14 | 11 | 6 |
| 0.4.1, only `search` with Nemotron 3 Ultra | 5 | 5 | 0 |

In between, `search` was solved in only 1 of 5 attempts with Nemotron, which led to the changes in the prover. Of the other two failures, one was in logic, and one came from a model that insisted on fields that the task had told it to ignore.

## Before and after 0.5.0

Version 0.5.0 lets `match` and `if` give a value, since models kept writing it that way, and made code shorter. On 31 December 2026, three models got the six tasks without a proof twice with 0.4.2 and twice with 0.5.0:

| Version | Attempts | Solved | In the first round | Rounds on average | Characters of the last file |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.4.2 | 36 | 35 | 26 | 1.47 | 3,200 |
| 0.5.0 | 36 | 32 | 28 | 1.14 | 2,600 |

Programs became about a fifth shorter, and fewer rounds were needed. The habits that 0.4.1 answered with a message are now mostly part of the language.

Fewer attempts were solved in the end. The four that were not had been accepted by the tools, and failed the hidden tests for reasons that have nothing to do with the new forms: two of Nemotron 3 Ultra had the mistake with transfers again, one insisted on fields that it was told to ignore, and one was right but so slow that it reached the step limit of `factory test`. With so few attempts, 35 and 32 are not reliably different.

## What this does not show

- The numbers are small. They tell what models stumble over, and not which model is better or how much better a version is.
- The tasks are short. Nothing here is about large programs or changes to existing ones.
- Prices, speed and versions of models change. The names are those that the services used that day. GLM and Nemotron were free versions offered by a third party.

## Repeat it

The tasks, the hidden tests, solutions and all recorded attempts are in [evals/](../evals). The first command needs no model:

```
evals/run.py build/factory --check
MODEL_API_KEY=... evals/run.py build/factory --url https://api.example.com/v1 --model NAME
```

Any service with an OpenAI-compatible `/chat/completions` works, and may charge for it. The key is read from the variable and sent only to that service. Factory itself never calls a model, as [DESIGN.md](DESIGN.md#boundaries-of-the-toolchain) explains.

Each line of `evals/results.jsonl` is one attempt, with the version of Factory: `accepted` means that the tools were content, `solved` that the hidden tests passed too, and `problems` lists the codes of each round.
