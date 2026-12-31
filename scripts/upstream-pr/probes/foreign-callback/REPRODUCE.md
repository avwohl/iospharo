# Check the callback cases for Pharo VM PR #1246

Use a disposable 64-bit Pharo 14 or 15 image with `TFUFFICallbackTest`.
The scripts change only the image in memory.
Use an external time limit for each command. The original join can block the VM.

1. Open a Bash shell in the directory with the test sources.
2. Set `VM` and `IMAGE` to the full paths of the executable and image.
3. Compile the three libraries. The commands require POSIX threads and a C compiler.

```bash
case $(uname -s) in
  Darwin) flags=(-dynamiclib) ;;
  Linux)  flags=(-shared -fPIC) ;;
esac
for lib in join threadCheck registration; do
  cc -O2 -pthread "${flags[@]}" "$lib.c" -o "$lib.lib"
done
```

4. Select GNU `timeout` or `gtimeout`. Run one VM at a time.

```bash
limit=$(command -v timeout || command -v gtimeout)
run_probe() {
  "$limit" -k 5 30 "$VM" --headless "$IMAGE" st --quit "$PWD/$1.st"
}
```

5. Run the join with a worker for C and the VM runner for the callback.
6. Check that both tests report 20 correct answers.
   The second test also checks the native threads and rejects two incompatible pairs.

```bash
export JOIN_TEST_LIB="$PWD/join.lib"
JOIN_ON_WORKER=1 run_probe join
export JOIN_TEST_LIB="$PWD/threadCheck.lib"
run_probe binding
```

7. Check both orders for registration. Expect five results of 42 in each run.
   Check the order in the log. The 150 ms delay favors one order but cannot guarantee it.

```bash
export REGISTRATION_LIB="$PWD/registration.lib"
AFTER_RETURN=0 run_probe registration
AFTER_RETURN=1 run_probe registration
```

8. Run the original join last. Use the VM thread for both operations.

```bash
export JOIN_TEST_LIB="$PWD/join.lib"
JOIN_ON_WORKER=0 run_probe join
```

On macOS arm64 with Pharo 15 build 393, parent `0b4d5a5d8e` passed the last check 20 times.
On PR `d4d0ada119`, the last check stopped at the first call until the time limit expired.
The example requires a native function that can run on a worker.
A callback cannot wait for that worker while the worker waits for the callback.
