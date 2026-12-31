# Review a Pharo change

## Before the change

1. Check the [proposal list](STATUS.md) and the current target branch.
2. Look for open and merged PRs that change the same behavior.
3. Reproduce the problem on a clean base. Record the commit, image build, VM, OS and architecture.
4. Describe one client that already works. Predict the result before you read the proposed solution.

## Independent check

Use a separate review session when practical. Give the reviewer the two revisions, test setup and client behavior. Ask for a case that works on the base and fails with the change.

1. Change one condition. For a callback, reverse which caller waits for the other.
2. For a shared resource, identify the owner and the process that can release it.
3. Check cancellation before acquisition, during use and after release.
4. Check the next operation or use a third process to observe the result.
5. Force the order with a semaphore or process steps where possible. Set an external limit for a VM that can hang.
6. Run the same test on both revisions. On this machine, use [vmrun.sh](../../scripts/vmrun.sh).

## Evidence for review

| Check | Base | Proposed revision |
|---|---|---|
| Reported defect | Reproduces | Passes |
| Client that already works | Passes | Passes |
| Next operation or independent observer | Record the result | Meets the contract |
| Related suite and CI | Record the exact selection and skips | Explain all differences |

- For a test change, verify that the test detects deliberately incorrect behavior.
- Check the test count, skips, expected failures and unexpected passes. An empty selection gives no evidence.
- Use a real client as well as any test doubles. Run the new case in normal CI where possible.
- For each platform claim, name the platform you tested. Mark the others as untested.
- After a repair, check the other operations that share the resource. Repeat the comparison on the current base.
- Hold the change if a client regresses. Record any intentional change to the contract for maintainer review.
