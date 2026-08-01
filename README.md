# swap

Swap (exchange) 2 files on a filesystem in-place. Implemented using native C APIs (POSIX and Linux syscalls, and Win32 for the respective platforms).

## Compilation

### POSIX (macOS and Linux)

You will need to have GNU Make along with a C23-capable compiler installed. This project defaults to Clang, but GCC is supported as well.

```sh
cd posix
make install
```

### Windows

You will need to have Visual Studio installed, in order that you can acquire the developer command prompt/PowerShell, which exposes the required `cl` command. Inside either of those, run:

```powershell
cd windows
cl src\swap.c pathcch.lib shlwapi.lib
```

## Notes

The functionality of both implementations is not completely identical. The POSIX, non-Linux implementation temporarily moves paths into a temporary directory whilst the swap is carried out, whereas the Windows implementation just renames them in-place. This is because, on POSIX, `rename` always overwrites the destination and there is no good way to check before renaming that the destination does not already exist. (A simple `if destination doesn't exist then rename source to destination` doesn't work because it doesn't account for TOCTOU between the if-check and actual rename.) However, Win32's `MoveFile` does not overwrite the destination.

It is worth noting that Linux, since 3.15, supports a `RENAME_EXCHANGE` syscall which can atomically swap files - in this case, the command will simply use that directly and therefore won't move anything into any temporary directory at all as it is not neccessary.

Additionally, the Windows implementation is currently the only one handling cancellation for slow swap operations (e.g. network shares and slow drives). This is still to-do on POSIX.
