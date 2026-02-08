CC := clang
CFLAGS := -std=c23 -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=800 -flto -Wall -Wextra -O3 -MMD -MP
LDFLAGS := -flto

HELPERDIR := ..
SRCDIR := src
OBJDIR := build
PREFIX ?= $(HOME)/.local
BINDIR := $(PREFIX)/bin

$(OBJDIR):
	mkdir -p $(OBJDIR)

$(OBJDIR)/except.o: $(HELPERDIR)/except.c
	$(CC) -c $(CFLAGS) $< -o $@

$(OBJDIR)/swap.o: $(SRCDIR)/swap.c | $(OBJDIR)
	$(CC) -c $(CFLAGS) $< -o $@

$(OBJDIR)/swap: $(OBJDIR)/except.o $(OBJDIR)/swap.o
	$(CC) $(LDFLAGS) $^ -o $@

install: $(OBJDIR)/swap
	mkdir -p $(BINDIR)
	cp $< $(BINDIR)/swap
