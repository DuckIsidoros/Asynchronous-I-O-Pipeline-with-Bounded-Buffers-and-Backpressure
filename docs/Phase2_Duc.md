### Problem 1:

- Problem description: Since I try to paste negative numbers into -w, -q, -b and it gets SIGABRT instead of exit code 1.
- I have developed the input errors as exit code 1 instead of SIGABRT since SIGABRT is used for internal bugs rather than external bugs.
- Solution:
