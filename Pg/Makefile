# Copyright AStarship <https://astarship.net>.
#
# SubsecondDb Postgres extension — build via pgxs.
#
# Standard pgxs build: PG_CONFIG points at the Postgres we're building against.
#   make            -> builds subseconddb.so into the build dir
#   make install    -> installs the .so + SQL + control into the PG sharedir
#
# Replaces the broken CMakeFiles.txt stub (a 177-byte misnamed file that
# references a non-existent main.cpp and adds an executable, not an extension
# module). That stub is left in place (deletion is a human decision); this
# Makefile is the working build entry point.
#
# NOTE: subseconddb.c is a DRAFT. It currently has hard compile errors
# (undefined `subsecondid` type, `uint32_u32` union, bogus JSONB macros,
# a placeholder #include "...h", and a duplicated PG_MODULE_MAGIC). The build
# system here is correct; the C source needs to be brought to a compilable
# state before `make` produces a .so. See the compile log for the exact
# errors. The SQL extension (subseconddb--1.0.sql) is pure SQL and does NOT
# depend on the .so to load.

MODULE_big = subseconddb
EXTNAME    = subseconddb
EXTVERSION = 1.0

# The extension's C sources.
OBJS = subseconddb.o

# Data files (SQL + any supporting) installed alongside the module.
DATA = subseconddb--1.0.sql \
       subseconddb--1.0--002--mmol-chunking-and-compression.sql

# The control file lives at the repo root (../control), not in Pg/. pgxs
# expects it in the build dir; copy it in during the build.
CONTROL = subseconddb.control

PG_CFLAGS = -I.

# pgxs lives here (from pg_config --pgxs).
PG_CONFIG ?= $(shell which pg_config)
PGXS := $(shell $(PG_CONFIG) --pgxs)
include $(PGXS)
