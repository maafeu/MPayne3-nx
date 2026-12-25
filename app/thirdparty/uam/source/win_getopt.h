#pragma once
// ssx-nx (2026-11-14): the getopt_long subset source/main.cpp uses, for the PC uam built for the MSVC ABI
// (tools/build_deko3d_tools.bat; the base builds it with MinGW, which has <getopt.h>). Short options with an argument
// (attached, "-ofile", or the next word, "-o file"), long options ("--out=file" or "--out file"), flags without one, and
// GNU's order: the words that are not options are moved after the options, so optind points at the first of them. An
// unknown option or a missing argument returns '?'. Not used on any other compiler.
#include <cstring>

#define no_argument 0
#define required_argument 1
#define optional_argument 2

struct option {
	const char *name;
	int has_arg;
	int *flag;
	int val;
};

static char *optarg = nullptr;
static int optind = 1;

static inline int getopt_long(int argc, char *const argv_in[], const char *shortopts, const struct option *longopts,
                              int *longindex)
{
	char **argv = const_cast<char **>(argv_in);
	static int next = 1;       // the next word to read
	static int moved = 0;      // words that are not options, moved to the end
	optarg = nullptr;
	while (next < argc - moved) {
		char *w = argv[next];
		if (w[0] != '-' || w[1] == '\0') {
			// Not an option: rotate it to the end, keep the order of the others.
			for (int k = next; k < argc - 1; ++k)
				argv[k] = argv[k + 1];
			argv[argc - 1] = w;
			++moved;
			continue;
		}
		if (w[1] == '-' && w[2] == '\0') {  // "--": the rest are not options
			++next;
			break;
		}
		++next;
		if (w[1] == '-') {
			const char *name = w + 2;
			const char *eq = std::strchr(name, '=');
			size_t len = eq ? size_t(eq - name) : std::strlen(name);
			for (int i = 0; longopts && longopts[i].name; ++i) {
				if (std::strlen(longopts[i].name) != len || std::strncmp(longopts[i].name, name, len) != 0)
					continue;
				if (longindex)
					*longindex = i;
				if (longopts[i].has_arg != no_argument) {
					if (eq)
						optarg = const_cast<char *>(eq + 1);
					else if (longopts[i].has_arg == required_argument && next < argc - moved)
						optarg = argv[next++];
					else if (longopts[i].has_arg == required_argument)
						return '?';
				}
				if (longopts[i].flag) {
					*longopts[i].flag = longopts[i].val;
					return 0;
				}
				return longopts[i].val;
			}
			return '?';
		}
		const char c = w[1];
		const char *p = std::strchr(shortopts, c);
		if (!p)
			return '?';
		if (p[1] == ':') {
			if (w[2] != '\0')
				optarg = w + 2;
			else if (next < argc - moved)
				optarg = argv[next++];
			else
				return '?';
		}
		return c;
	}
	optind = next;
	return -1;
}
