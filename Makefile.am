##  All paths are relative to the top-level build or source directory.
WARNINGS = $(CC_WARNINGS)
sql_inputs =

@am__include@ @am__quote@support/flags.mk@am__quote@

include Makefile.libs
include storage/methods.am
include history/methods.am

# Automake searches the build root before the source root.  Qualify
# generated header names with their directory so a quoted include in
# a source file cannot find a shipped copy beside it first.
AM_CPPFLAGS = -I$(builddir)/include -I$(srcdir)/include \
    -I$(builddir)/storage -I$(srcdir)/storage -I$(builddir)/history \
    -I$(srcdir)/history -I$(srcdir)/tests \
    $(object_cppflags)

# Both SQLite and Berkeley DB storage may use compression.
storage_ldflags = $(BDB_LDFLAGS) $(SQLITE3_LDFLAGS) $(ZLIB_LDFLAGS)
storage_libs = $(BDB_LIBS) $(SQLITE3_LIBS) $(ZLIB_LIBS)

# Keep libtool's normal shared/static behavior in a build without installation.
inn_library = lib/libinn.la
storage_library = storage/libinnstorage.la
history_library = history/libinnhist.la
noinst_LTLIBRARIES = $(inn_library) $(storage_library) $(history_library)
# A version change alone must relink the libraries.
$(noinst_LTLIBRARIES): $(srcdir)/Makefile.libs

lib_libinn_la_LDFLAGS = -rpath $(libdir) -version-info $(libinn_version) \
    $(SQLITE3_LDFLAGS) $(ZLIB_LDFLAGS)
# sqlite-helper.c uses SQLite. Record that dependency in libinn so Libtool
# supplies it when linking programs that use the library.
lib_libinn_la_LIBADD = $(LTLIBOBJS) $(SQLITE3_LIBS) $(ZLIB_LIBS)
lib_libinn_la_SOURCES = $(libinn_sources)

# innbind is installed setuid root, while installed INN libraries are owned
# by the news user.  Give it a private archive even with --disable-static.
noinst_LIBRARIES = lib/libinn_innbind.a
lib_libinn_innbind_a_SOURCES = $(libinn_sources)
lib_libinn_innbind_a_CFLAGS = $(AM_CFLAGS)
EXTRA_lib_libinn_innbind_a_SOURCES = $(EXTRA_lib_libinn_p_a_SOURCES)
lib_libinn_innbind_a_LIBADD = $(LIBOBJS:lib/%=lib/libinn_innbind_a-%)
lib_libinn_innbind_a_DEPENDENCIES = $(lib_libinn_innbind_a_LIBADD)

storage_libinnstorage_la_SOURCES = storage/expire.c storage/interface.c \
    storage/methods.c storage/ov.c storage/overdata.c storage/overview.c \
    storage/ovmethods.c storage/token.c storage/tombstone.c \
    $(storage_method_sources)
storage_libinnstorage_la_LDFLAGS = -rpath $(libdir) -version-info $(libinnstorage_version) \
    $(storage_ldflags)
storage_libinnstorage_la_LIBADD = lib/libinn.la $(storage_libs)

history_libinnhist_la_SOURCES = history/his.c history/hismethods.c \
    $(history_method_sources)
history_libinnhist_la_LDFLAGS = -rpath $(libdir) -version-info $(libinnhist_version) \
    $(SQLITE3_LDFLAGS)
history_libinnhist_la_LIBADD = storage/libinnstorage.la lib/libinn.la $(SQLITE3_LIBS)

# Keep the storage search paths with these libraries.  A database prefix
# may contain unrelated libraries that would otherwise override LDFLAGS.
# History clients use libinnstorage through libinnhist.  Supply its
# external libraries even when Libtool omits indirect dependencies.
history_libraries = $(storage_ldflags) $(history_library) $(inn_library) $(storage_libs)
storage_libraries = $(storage_ldflags) $(storage_library) $(inn_library) $(storage_libs)
# hisv6 uses storage to parse and format tokens.
inn_libraries = $(storage_ldflags) $(history_library) $(storage_library) \
    $(inn_library) $(storage_libs)

AM_LDFLAGS = $(profile_link_flags)

include support/programs.am
include support/daemons.am
noinst_PROGRAMS = $(control_programs) $(authprogs_programs) $(backends_programs) $(expire_programs) \
    $(frontends_programs) $(storage_method_programs) $(history_method_programs) \
    innd/innd innd/tinyleaf nnrpd/nnrpd innfeed/innfeed
check_PROGRAMS =
EXTRA_PROGRAMS = innfeed/tst $(frontends_optional) $(contrib_programs)

include include/headers.mk

public_headers = include/inn/portable-getaddrinfo.h include/inn/portable-getnameinfo.h \
    include/inn/portable-macros.h include/inn/portable-socket.h \
    include/inn/portable-stdbool.h include/inn/system.h include/inn/version.h
storage_tables = storage/methods.c storage/methods.h storage/ovmethods.c storage/ovmethods.h
history_tables = history/hismethods.c history/hismethods.h
parser_sources = innfeed/config_l.c innfeed/config_y.c innfeed/config_y.h
distributed_sources = $(storage_tables) $(history_tables) $(parser_sources) \
    $(sql_inputs:.sql=.c) $(sql_inputs:.sql=.h)
generated_sources = $(public_headers) $(distributed_sources)
# bmake must publish build outputs locally even when a release ships copies.
.NOPATH: $(generated_sources)
CLEANFILES = $(public_headers) $(public_headers:%=%.tmp) lib/sqlite-helper-gen \
    $(EXTRA_PROGRAMS) $(EXTRA_LIBRARIES)
MAINTAINERCLEANFILES = $(distributed_sources)
DISTCLEANFILES = LIST.manifest LIST.real
if SEPARATE_BUILD
# These files are shipped in releases.  Copies in a separate build tree
# were created by this build and should be removed by distclean.
DISTCLEANFILES += $(distributed_sources) $(documents)
endif


# The descriptors are source-tree inputs, including in a VPATH build.
$(srcdir)/storage/methods.am: $(srcdir)/storage/buildconfig.in $(srcdir)/storage/*/*method.config
	cd "$(srcdir)/storage" && $(PERL) buildconfig.in --automake >methods.am.$$$$ \
	    && mv methods.am.$$$$ methods.am
$(srcdir)/history/methods.am: $(srcdir)/history/buildconfig.in $(srcdir)/history/*/hismethod.config
	cd "$(srcdir)/history" && $(PERL) buildconfig.in --automake >methods.am.$$$$ \
	    && mv methods.am.$$$$ methods.am

# Each stamp owns a complete set of generated files.  A missing public copy
# can be restored independently while parallel consumers read its siblings.
.inn-gen/storage/tables.stamp: $(srcdir)/storage/buildconfig.in $(srcdir)/storage/methods.am
	$(MKDIR_P) "$(@D)"
	(cd "$(srcdir)/storage" && $(PERL) buildconfig.in "$(abs_builddir)/$(@D)")
	touch "$@"
$(storage_tables): .inn-gen/storage/tables.stamp

.inn-gen/history/tables.stamp: $(srcdir)/history/buildconfig.in $(srcdir)/history/methods.am
	$(MKDIR_P) "$(@D)"
	(cd "$(srcdir)/history" && $(PERL) buildconfig.in "$(abs_builddir)/$(@D)")
	touch "$@"
$(history_tables): .inn-gen/history/tables.stamp

lib/sqlite-helper-gen: $(srcdir)/lib/sqlite-helper-gen.in support/fixscript
	$(MKDIR_P) lib
	$(SHELL) support/fixscript -i "$(srcdir)/lib/sqlite-helper-gen.in" "$@"

sql_stamps = $(sql_inputs:%.sql=.inn-gen/%.stamp)
$(sql_stamps): lib/sqlite-helper-gen $(srcdir)/Makefile.am
	$(MKDIR_P) "$(@D)"
	(cd "$(srcdir)" && $(PERL) "$(abs_builddir)/lib/sqlite-helper-gen" \
	    --output-dir "$(abs_builddir)/$(@D)" "$(@:.inn-gen/%.stamp=%.sql)")
	touch "$@"

$(distributed_sources):
	$(MKDIR_P) "$(@D)"
	cp -f ".inn-gen/$@" "$@.tmp" && mv -f "$@.tmp" "$@"

.PHONY: clean-generated-cache
clean-generated-cache:
	rm -rf .inn-gen
clean-local: clean-generated-cache

# On case-insensitive file systems, the bootstrap goal matches BOOTSTRAP.
.PHONY: production bootstrap warnings optional depend profiled
production: $(noinst_PROGRAMS) $(noinst_LTLIBRARIES)
bootstrap: $(distributed_sources)
# The individual compilation rules order their generated inputs. Keep all,
# warnings and any accompanying goals in the same make process.
all-am: $(generated_sources)
warnings: all
optional: $(frontends_optional)

# Dependency tracking is integrated into each compiler invocation.
depend: all

include support/profile.am
include tests/tests.am
include support/workflows.am

# The compiler records the actual includes after the first compilation.
# support/flags.mk supplies the first-build object groups for this make.
$(header_objects): $(header_order) $(public_headers)
$(storage_header_objects): $(header_order) storage/methods.h storage/ovmethods.h
$(history_header_objects): $(header_order) history/hismethods.h

include support/compat.am
