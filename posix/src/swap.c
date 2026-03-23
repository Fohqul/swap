#define _GNU_SOURCE // glibc seemingly only exposes `syscall` when this is
                    // defined, even if musl always exposes it
#include <errno.h>
#include <libgen.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/fcntl.h>
#include <linux/fs.h>
#include <linux/limits.h>
#include <sys/syscall.h>

#if defined(RENAME_EXCHANGE) && defined(SYS_renameat2)
#define CAN_EXCHANGE 1
#endif
#endif

__attribute__((noreturn)) void except(const char *message, ...) {
	va_list args;
	va_start(args, message);
	vfprintf(stderr, message, args);
	va_end(args);
	exit(EXIT_FAILURE);
}

static char *xstrdup(const char *s) {
	char *copy = strdup(s);
	if (copy == NULL)
		except("xstrdup: failed to duplicate '%s': %s\n", s,
		       strerror(errno));
	return copy;
}

static void xlstat(const char *path, struct stat *sb) {
	if (lstat(path, sb) != 0)
		except("xlstat: %s: %s\n", path, strerror(errno));
}

static void add_trailing_slash(char *path) {
	const size_t length = strlen(path);
	// no check is made for empty strings because the paths are derived from
	// command-line arguments and those can never be empty strings
	if (path[length - 1] == '/')
		return;
	if (length + 1 >= PATH_MAX)
		except("Exceeded maximum path length: %s\n", path);
	path[length] = '/';
	path[length + 1] = '\0';
}

static char *remove_trailing_slashes(char *path) {
	for (size_t length = strlen(path);
	     length > 0 && path[length - 1] == '/'; --length)
		path[length - 1] = '\0';
	return path;
}

/**
 * Differs from `realpath` in that it does not resolve the leaf if it is a
 * symlink, and adds a trailing `/` to make prefix-checking easy
 */
static char *get_absolute_path(const char *path, const struct stat *path_sb) {
	char *path_copy = xstrdup(path);
	char *path_dir = dirname(path_copy);

	struct stat path_dir_sb;
	xlstat(path_dir, &path_dir_sb);
	if (path_sb->st_dev != path_dir_sb.st_dev ||
	    path_sb->st_ino == path_dir_sb.st_ino)
		// I can't think of an actual, tangible reason to
		// disallow this, but allowing it *cannot*
		// possibly be a good idea
		except("Refusing to swap a mountpoint: %s\n", path);

	char *resolved = malloc(PATH_MAX);
	if (resolved == NULL)
		except("Failed to allocate memory for resolved path\n");
	if (realpath(path_dir, resolved) == NULL)
		except("Failed to get real path for '%s'\n", path_dir);
	add_trailing_slash(resolved);
	free(path_copy);
	path_copy = xstrdup(path);
	remove_trailing_slashes(path_copy);
	char *path_base = basename(path_copy);
	strncat(resolved, path_base, PATH_MAX - strlen(resolved) - 1);
	free(path_copy);
	// append trailing `/` so that comparing e.g. `/foo/bar`
	// and `/foo/barbaz` does not lead to a false positive
	add_trailing_slash(resolved);
	return resolved;
}

static void xrename(const char *source, const char *destination) {
	if (rename(source, destination) != 0)
		except("rename: '%s' to '%s': %s\n", source, destination,
		       strerror(errno));
}

static void xmv(char *source, char *destination) {
	pid_t pid = fork();

	if (pid == 0) {
		execvp("mv", (char *[]){"mv", source, destination, NULL});
		perror("execvp");
		exit(EXIT_FAILURE);
	} else if (pid > 0) {
		int status;
		waitpid(pid, &status, 0);
		if (!WIFEXITED(pid))
			except("mv: '%s' to '%s': terminated abnormally\n",
			       source, destination);
		const int exit_code = WEXITSTATUS(status);
		if (exit_code != 0)
			except("mv: '%s' to '%s': %s\n", source, destination,
			       strerror(errno));
	} else {
		perror("fork");
		exit(EXIT_FAILURE);
	}
}

int main(int argc, char *argv[]) {
	if (argc != 3) {
		fputs("Must specify 2 paths to swap\n", stderr);
		return EXIT_FAILURE;
	}

	char *path1 = argv[1], *path2 = argv[2];
	struct stat path1_sb, path2_sb;
	xlstat(path1, &path1_sb);
	xlstat(path2, &path2_sb);
	char *path1_absolute = get_absolute_path(path1, &path1_sb),
	     *path2_absolute = get_absolute_path(path2, &path2_sb);

	if (strncmp(path1_absolute, path2_absolute, PATH_MAX) == 0) {
		fprintf(stderr, "Cannot swap real path '%s' with itself!\n",
		        path1_absolute);
		return EXIT_FAILURE;
	}

	const size_t path1_length = strlen(path1_absolute),
	             path2_length = strlen(path2_absolute);
	// already checked that they aren't the same path - so
	// if they're the same length but different paths they
	// necessarily cannot be ancestor/descendant
	if (path1_length != path2_length) {
		// ugly! but I don't know any better way of doing this
		size_t alleged_ancestor_length;
		char *alleged_ancestor, *alleged_descendant;
		if (path1_length > path2_length) {
			alleged_ancestor = path2_absolute;
			alleged_ancestor_length = path2_length;
			alleged_descendant = path1_absolute;
		} else {
			alleged_ancestor = path1_absolute;
			alleged_ancestor_length = path1_length;
			alleged_descendant = path2_absolute;
		}

		// a descendant's absolute path will always start with
		// the ancestor's absolute path when there is a trailing
		// `/` on both
		if (strncmp(alleged_ancestor, alleged_descendant,
		            alleged_ancestor_length) == 0) {
			fprintf(stderr,
			        "Cannot swap descendant '%s' with its ancestor "
			        "'%s'\n",
			        remove_trailing_slashes(alleged_descendant),
			        remove_trailing_slashes(alleged_ancestor));
			return EXIT_FAILURE;
		}
	}

	free(path1_absolute);
	free(path2_absolute);

#if CAN_EXCHANGE
	bool same_device = path1_sb.st_dev == path2_sb.st_dev;
	if (same_device) {
		// musl has no wrapper for `renameat2`, so we use a direct
		// syscall
		if (syscall(SYS_renameat2, AT_FDCWD, path1, AT_FDCWD, path2,
		            RENAME_EXCHANGE) == 0)
			return EXIT_SUCCESS;

		perror("renameat2");
	}
#endif

	char *path1_copy = xstrdup(path1);
	char *path1_dir = dirname(path1_copy);
	char template[PATH_MAX];
	snprintf(template, sizeof(template), "%s/swaputil.XXXXXX", path1_dir);
	char *tmp = mkdtemp(template);
	if (tmp == NULL) {
		fprintf(stderr,
		        "Failed to create temporary directory with template "
		        "'%s': %s\n",
		        template, strerror(errno));
		return EXIT_FAILURE;
	}
	free(path1_copy);

	char path1_tmp[PATH_MAX];
	snprintf(path1_tmp, sizeof(path1_tmp), "%s/tmp", tmp);
	xrename(path1, path1_tmp);

#if CAN_EXCHANGE
	if (same_device)
#else
	if (path1_sb.st_dev == path2_sb.st_dev)
#endif
	{
		// Writing to disk can be avoided when both paths are on the
		// same device by simply renaming/moving
		// I don't shell out to `mv` here because of the overhead from
		// spawning a new process with `fork` and `execvp`
		xrename(path2, path1);
		xrename(path1_tmp, path2);
	} else {
		// Since we're swapping cross-device in this case, we
		// unfortunately can't avoid copying the data
		// Shelling out to `mv` because it's a very mature and complete
		// coreutil implementation, and I don't trust myself to
		// reimplement copying correctly
		xmv(path2, path1);
		xmv(path1_tmp, path2);
	}

	rmdir(tmp);
}
