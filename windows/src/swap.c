#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <windows.h>
#include <PathCch.h>
#include <Shlwapi.h>

__declspec(noreturn) void except(LPCWSTR message, ...) {
	va_list args;
	va_start(args, message);
	vfwprintf(stderr, message, args);
	va_end(args);
	exit(EXIT_FAILURE);
}

LPWSTR get_last_error_message(void) {
	LPWSTR message;
	DWORD code = GetLastError();
	if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
	                       FORMAT_MESSAGE_FROM_SYSTEM,
	                   0, code, 0, (LPTSTR)&message, 1, NULL) == 0)
		except(
		    L"get_last_error_message: %d\n\tOriginal error code: %d\n",
		    GetLastError(), code);

	return message;
}

LPWSTR get_error_message(DWORD code) {
	LPWSTR message;
	if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
	                       FORMAT_MESSAGE_FROM_SYSTEM,
	                   0, code, 0, (LPTSTR)&message, 1, NULL) == 0)
		except(
		    L"get_last_error_message: %d\n\tOriginal error code: %d\n",
		    GetLastError(), code);

	return message;
}

LPWSTR get_final_path_name(LPCWSTR path, size_t *path_final_length) {
	LPWSTR path_full = malloc(MAX_PATH * sizeof(WCHAR));
	if (path_full == NULL)
		except(L"get_final_path_name: malloc: path_full\n");
	DWORD path_full_length =
	    GetFullPathNameW(path, MAX_PATH, path_full, NULL);
	if (path_full_length >= MAX_PATH)
		except(L"get_final_path_name: GetFullPathNameW: full path too "
		       L"long: %d characters\n",
		       path_full_length);
	else if (path_full_length == 0)
		except(L"get_final_path_name: GetFullPathNameW: %ls\n",
		       get_last_error_message());

	HANDLE handle = CreateFileW(
	    path_full, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
	    NULL, OPEN_EXISTING,
	    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (handle == INVALID_HANDLE_VALUE)
		except(L"get_final_path_name: could not open '%ls': %ls\n",
		       path_full, get_last_error_message());

	LPWSTR path_final = malloc(MAX_PATH * sizeof(WCHAR));
	if (path_final == NULL)
		except(L"get_final_path_name: malloc: path_final\n");
	*path_final_length = (size_t)GetFinalPathNameByHandleW(
	    handle, path_final, MAX_PATH, VOLUME_NAME_DOS);
	CloseHandle(handle);
	if (*path_final_length >= MAX_PATH)
		except(L"Final path too long: %d characters\n",
		       *path_final_length);
	else if (*path_final_length == 0)
		except(L"get_final_path_name: GetFinalPathNameByHandleW: %ls\n",
		       get_last_error_message());
	else if (path_final[*path_final_length - 1] == '\\')
		except(L"Refusing to swap volume, device or root '%ls'\n",
		       path_full);

	return path_final;
}

void get_volume_path_name(LPCWSTR path, LPWSTR path_volume) {
	// basename is removed because `GetVolumePathNameW` resolves it if it's
	// a reparse point, whereas we want the volume name of the reparse point
	// itself
	LPWSTR path_dir = wcsdup(path);
	if (path_dir == NULL)
		except(L"get_volume_path_name: wcsdup: '%ls': path_dir: %s\n",
		       path, strerror(errno));

	HRESULT remove_file_spec_result =
	    PathCchRemoveFileSpec(path_dir, MAX_PATH);
	if (FAILED(remove_file_spec_result))
		except(L"get_volume_path_name: PathCchRemoveFileSpec: %ls\n",
		       get_error_message(remove_file_spec_result));

	if (GetVolumePathNameW(path_dir, path_volume, MAX_PATH) == 0)
		except(L"get_volume_path_name: GetVolumePathNameW: volume path "
		       L"of '%s': %ls\n",
		       path, get_last_error_message());

	free(path_dir);
}

LPWSTR
move_to_tmp(LPCWSTR path, const size_t path_length) {
	const size_t tmp_length = path_length + 7;
	if (tmp_length > MAX_PATH)
		except(L"move_to_tmp: temporary path name too long: %d "
		       L"characters\n",
		       tmp_length);

	// Windows is almost always case-insensitive
	static LPCWSTR available_characters =
	    L"abcdefghijklmnopqrstuvwxyz0123456789";
	const size_t available_characters_length = wcslen(available_characters);

	LPWSTR tmp = malloc(MAX_PATH * sizeof(wchar_t));
	memcpy_s(tmp, MAX_PATH * sizeof(wchar_t), path,
	         path_length * sizeof(wchar_t));

	tmp[path_length] = L'.';
	// `tmp[path_length + 1]` through `tmp[path_length + 6]` are
	// the random/unique characters
	tmp[tmp_length] = L'\0';

	BOOL success = FALSE;
	while (!success) {
		for (int i = 1; i < 7; i++)
			tmp[tmp_length - i] =
			    available_characters[rand() %
			                         available_characters_length];

		success = MoveFileW(path, tmp);

		if (!success && GetLastError() != ERROR_ALREADY_EXISTS)
			except(L"move_to_tmp: MoveFileW: '%ls' to '%ls': %ls\n",
			       path, tmp, get_last_error_message());
	}

	return tmp;
}

static volatile BOOL cancelled = FALSE;

BOOL WINAPI ctrl_handler(DWORD ctrl_type) {
	switch (ctrl_type) {
	case CTRL_BREAK_EVENT:
	case CTRL_C_EVENT:
	case CTRL_CLOSE_EVENT:
	case CTRL_SHUTDOWN_EVENT:
		printf("Cancelling swap operation and undoing changes - please "
		       "do not interrupt\n");
		cancelled = TRUE;
		return TRUE;
	default:
		return FALSE;
	}
}

static volatile float progressions[2] = {0};

enum operation { path1_to_path2, path2_to_path1 };

struct copy_context {
	LPCWSTR source;
	LPCWSTR destination;
	enum operation operation;
};

void progress_bars_update(const size_t length,
                          PCONSOLE_SCREEN_BUFFER_INFO info) {
	static const char complete = '#';
	static const char incomplete = '.';

	static BOOL first_write = TRUE;
	if (!first_write)
		fputs("\r\x1b[1A", stdout);

	for (unsigned int i = 0; i < sizeof(progressions) / sizeof(float);
	     ++i) {
		fputs(i == 0 ? "Copy of path 1 to path 2"
		             : "Copy of path 2 to path 1",
		      stdout);
		printf("\x1b[%dC\x1b[%zuD", info->srWindow.Right, length + 5);
		const float progress = progressions[i];
		const int percentage = roundf(progress * 100);
		printf("%d%%", percentage);
		if (percentage < 100)
			if (percentage < 10)
				fputs("  ", stdout);
			else
				fputc(' ', stdout);
		fputc('[', stdout);
		const size_t progress_bar_completed = roundl(length * progress);
		for (unsigned int j = 0; j < length; ++j)
			fputc(j < progress_bar_completed ? complete
			                                 : incomplete,
			      stdout);
		fputc(']', stdout);
	}

	first_write = FALSE;
}

DWORD progress_bars_init(LPVOID data) {
	CONSOLE_SCREEN_BUFFER_INFO info;
	HANDLE stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
	if (stdout_handle == INVALID_HANDLE_VALUE) {
		fprintf(stderr,
		        "progress_bars_init: GetStdHandle: stdout: %ls\n",
		        get_last_error_message());
		return EXIT_FAILURE;
	}
	if (!GetConsoleScreenBufferInfo(stdout_handle, &info)) {
		fprintf(stderr,
		        "progress_bars_init: GetConsoleScreenBufferInfo: %ls\n",
		        get_last_error_message());
		return EXIT_FAILURE;
	}

	DWORD mode;
	if (!GetConsoleMode(stdout_handle, &mode)) {
		fprintf(stderr, "progress_bars_init: GetConsoleMode: %ls\n",
		        get_last_error_message());
		return EXIT_FAILURE;
	}
	if (!SetConsoleMode(stdout_handle,
	                    mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
		fprintf(stderr, "progress_bars_init: SetConsoleMode: %ls\n",
		        get_last_error_message());
		return EXIT_FAILURE;
	}

	const size_t length = round(info.srWindow.Right / 2 - 2);

	fputc(0x1b, stdout);
	fputc('7', stdout);

	while (progressions[0] != 1 || progressions[1] != 1) {
		if (cancelled)
			return EXIT_SUCCESS;
		progress_bars_update(length, &info);
		Sleep(1000);
	}

	progress_bars_update(length, &info);

	return EXIT_SUCCESS;
}

DWORD progress_routine(LARGE_INTEGER total_file_size,
                       LARGE_INTEGER total_bytes_transferred,
                       LARGE_INTEGER stream_size,
                       LARGE_INTEGER stream_bytes_transferred,
                       DWORD stream_number, DWORD callback_reason,
                       HANDLE source_file, HANDLE destination_file,
                       LPVOID data) {
	if (cancelled)
		return PROGRESS_CANCEL;

	struct copy_context *context = (struct copy_context *)data;
	progressions[context->operation == path1_to_path2 ? 0 : 1] =
	    (float)total_bytes_transferred.QuadPart /
	    (float)total_file_size.QuadPart;

	return PROGRESS_CONTINUE;
}

DWORD copy_path(LPVOID data) {
	struct copy_context *context = (struct copy_context *)data;
	if (!CopyFileExW(context->source, context->destination,
	                 progress_routine, data, &cancelled,
	                 COPY_FILE_COPY_SYMLINK | COPY_FILE_FAIL_IF_EXISTS)) {
		fprintf(stderr, "move_path: CopyFileExW: '%ls' to '%ls': %ls\n",
		        context->source, context->destination,
		        get_last_error_message());
		return EXIT_FAILURE;
	}

	return EXIT_SUCCESS;
}

void MoveFileWX(LPCWSTR source, LPCWSTR destination) {
	if (!MoveFileW(source, destination))
		except(L"MoveFileW: '%ls' to '%ls': %ls\n", source, destination,
		       get_last_error_message());
}

int wmain(int argc, LPWSTR argv[]) {
	if (argc != 3) {
		fputs("Must specify 2 paths to swap\n", stderr);
		return EXIT_FAILURE;
	}

	LPCWSTR path1 = argv[1], path2 = argv[2];
	size_t path1_final_length, path2_final_length;
	LPWSTR path1_final = get_final_path_name(path1, &path1_final_length),
	       path2_final = get_final_path_name(path2, &path2_final_length);

	if (wcsncmp(path1_final, path2_final, MAX_PATH) == 0)
		except(L"Cannot swap real path '%ls' with itself!\n",
		       path1_final);

	if (path1_final_length != path2_final_length) {
		int common_length =
		    PathCommonPrefixW(path1_final, path2_final, NULL);
		if (common_length == path1_final_length) {
			fprintf(stderr,
			        "Cannot swap descendant '%ls' with its "
			        "ancestor '%ls'\n",
			        path2, path1);
			return EXIT_FAILURE;
		} else if (common_length == path2_final_length) {
			fprintf(stderr,
			        "Cannot swap descendant '%ls' with its "
			        "ancestor '%ls'\n",
			        path1, path2);
			return EXIT_FAILURE;
		}
	}

	WCHAR path1_volume[MAX_PATH], path2_volume[MAX_PATH];
	get_volume_path_name(path1_final, path1_volume);
	get_volume_path_name(path2_final, path2_volume);
	const BOOL cross_volume =
	    wcsncmp(path1_volume, path2_volume, MAX_PATH) != 0;

	LPWSTR path1_tmp = move_to_tmp(path1_final, path1_final_length);

	/**
	 * What follows are 2 differing strategies:
	 *
	 * First, when doing a quick, simple same-volume swap, the classic:
	 * 	1. path1 -> path1_tmp
	 * 	2. path2 -> path1
	 * 	3. path1_tmp -> path2
	 * No special handling is particularly needed here; everything is
	 * atomic. But if we were swapping cross-volume, what happens internally
	 * is a copy-then-delete. In that case, if either one or both of the
	 * provided files are particularly big, or if either one or both of the
	 * involved volumes takes long to read from/write to (e.g. just really
	 * slow external drives or network shares) and the user opts to cancel
	 * the swap operation after we have already moved (thereby deleted) one
	 * of the files from their original paths (i.e. we've finished with step
	 * 2), we must then also (if we want to be responsible) restore the
	 * state to as it was prior. But since the file at path2 has finished
	 * copying to path1 and has been deleted from path2, we must copy that
	 * file /again/, this time back into path2, which is costly.
	 *
	 * We can prevent this using a different strategy:
	 * 	1. path1 -> path1_tmp
	 * 	2. path2 -> path2_tmp
	 * 	3. path1_tmp -> path2
	 * 	4. path2_tmp -> path1
	 * Steps 1 and 2 are simple atomic renames, which are practically
	 * instant. Steps 3 and 4, however, are copy-then-deletes, and if the
	 * user wishes to cancel the operation during them, we can simply cancel
	 * the copy-then-delete and move each of the paths from their temporary
	 * directories back into their original paths using again an atomic
	 * rename - no more copying needed. So, when performing a cross-device
	 * swap, we use this strategy.
	 */

	if (cross_volume) {
		if (!SetConsoleCtrlHandler(ctrl_handler, TRUE)) {
			fprintf(stderr, "SetConsoleCtrlHandler: %ls\n",
			        get_last_error_message());
			return EXIT_FAILURE;
		};

		LPWSTR path2_tmp = move_to_tmp(path2_final, path2_final_length);

		HANDLE threads[3];
		if ((threads[0] = CreateThread(NULL, 0, progress_bars_init,
		                               NULL, 0, NULL)) ==
		    INVALID_HANDLE_VALUE)
			fprintf(stderr, "CreateThread: progress bar: %ls\n",
			        get_last_error_message());

		struct copy_context _1to2_context = {path1_tmp, path2,
		                                     path1_to_path2},
		                    _2to1_context = {path2_tmp, path1,
		                                     path2_to_path1};
		if ((threads[1] = CreateThread(NULL, 0, copy_path,
		                               &_1to2_context, 0, NULL)) ==
		    INVALID_HANDLE_VALUE) {
			fprintf(stderr, "CreateThread: path 1 to path 2: %ls\n",
			        get_last_error_message());
			cancelled = TRUE;
			goto cleanup;
		}
		if ((threads[2] = CreateThread(NULL, 0, copy_path,
		                               &_2to1_context, 0, NULL)) ==
		    INVALID_HANDLE_VALUE) {
			fprintf(stderr, "CreateThread: path 2 to path 1: %ls\n",
			        get_last_error_message());
			cancelled = TRUE;
			goto cleanup;
		}

		if (WaitForMultipleObjects(3, threads, TRUE, INFINITE) ==
		    WAIT_FAILED) {
			fprintf(stderr, "WaitForMultipleObjects: %ls\n",
			        get_last_error_message());
			cancelled = TRUE;
			goto cleanup;
		};

	cleanup:
		if (cancelled) {
			printf("Reverting to previous state\n");

			DeleteFileW(path1);
			DeleteFileW(path2);

			if (!MoveFileW(path1_tmp, path1))
				fprintf(
				    stderr, "MoveFileW: '%ls' to '%ls': %ls\n",
				    path1_tmp, path1, get_last_error_message());
			if (!MoveFileW(path2_tmp, path2))
				fprintf(
				    stderr, "MoveFileW: '%ls' to '%ls': %ls\n",
				    path2_tmp, path2, get_last_error_message());
		} else {
			if (!DeleteFileW(path1_tmp))
				fprintf(stderr, "DeleteFileW: '%ls': %ls\n",
				        path1_tmp, get_last_error_message());
			if (!DeleteFileW(path2_tmp))
				fprintf(stderr, "DeleteFileW: '%ls': %ls\n",
				        path2_tmp, get_last_error_message());
		}

		if (!CloseHandle(threads[0]))
			fprintf(stderr, "CloseHandle: progress bar: %ls\n",
			        get_last_error_message());
		if (!CloseHandle(threads[1]))
			fprintf(stderr,
			        "CloseHandle: path 1 to path 2 copy: %ls\n",
			        get_last_error_message());
		if (!CloseHandle(threads[2]))
			fprintf(stderr,
			        "CloseHandle: path 2 to path 1 copy: %ls\n",
			        get_last_error_message());
		free(path2_tmp);
	} else {
		MoveFileWX(path2_final, path1_final);
		MoveFileWX(path1_tmp, path2_final);
	}

	free(path1_final);
	free(path2_final);
	free(path1_tmp);
}
