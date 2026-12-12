##  Generate the public headers used by INN and its clients.

include/inn/portable-getaddrinfo.h: $(srcdir)/include/portable/getaddrinfo.h
	$(SED) -e 's/"portable\//"inn\/portable-/g' \
	       -e 's/HAVE_GETADDRINFO/INN_HAVE_GETADDRINFO/g' \
	       -e 's/config\.h/inn\/system.h/g' \
	       -e 's/portable\/socket\.h/inn\/portable-socket.h/g' \
	    $(srcdir)/include/portable/getaddrinfo.h > $@.tmp && mv $@.tmp $@

include/inn/portable-getnameinfo.h: $(srcdir)/include/portable/getnameinfo.h
	$(SED) -e 's/"portable\//"inn\/portable-/g' \
	       -e 's/HAVE_GETNAMEINFO/INN_HAVE_GETNAMEINFO/g' \
	       -e 's/config\.h/inn\/system.h/g' \
	       -e 's/portable\/socket\.h/inn\/portable-socket.h/g' \
	    $(srcdir)/include/portable/getnameinfo.h > $@.tmp && mv $@.tmp $@

include/inn/portable-macros.h: $(srcdir)/include/portable/macros.h
	$(SED) 's/"portable\//"inn\/portable-/g' $(srcdir)/include/portable/macros.h \
	  > $@.tmp && mv $@.tmp $@

include/inn/portable-socket.h: $(srcdir)/include/portable/socket.h
	$(SED) -e 's/"portable\//"inn\/portable-/g' \
	       -e 's/HAVE_BROKEN_IN6_ARE_ADDR_EQUAL/INN_HAVE_BROKEN_IN6_ARE_ADDR_EQUAL/g' \
	       -e 's/HAVE_GETADDRINFO_ADDRCONFIG/INN_HAVE_GETADDRINFO_ADDRCONFIG/g' \
	       -e 's/HAVE_LONG_LONG_INT/INN_HAVE_LONG_LONG_INT/g' \
	       -e 's/HAVE_SOCKLEN_T/INN_HAVE_SOCKLEN_T/g' \
	       -e 's/HAVE_STRUCT_SOCKADDR_SA_LEN/INN_HAVE_STRUCT_SOCKADDR_SA_LEN/g' \
	       -e 's/HAVE_STRUCT_SOCKADDR_STORAGE/INN_HAVE_STRUCT_SOCKADDR_STORAGE/g' \
	       -e 's/HAVE_DECL_INET_ATON/INN_HAVE_DECL_INET_ATON/g' \
	       -e 's/HAVE_DECL_INET_NTOA/INN_HAVE_DECL_INET_NTOA/g' \
	       -e 's/HAVE_INET_ATON/INN_HAVE_INET_ATON/g' \
	       -e 's/HAVE_INET_NTOA/INN_HAVE_INET_NTOA/g' \
	       -e 's/HAVE_INET_NTOP/INN_HAVE_INET_NTOP/g' \
	       -e 's/config\.h/inn\/system.h/g' \
	    $(srcdir)/include/portable/socket.h > $@.tmp && mv $@.tmp $@

include/inn/portable-stdbool.h: $(srcdir)/include/portable/stdbool.h
	$(SED) -e 's/"portable\//"inn\/portable-/g' \
	       -e 's/HAVE__BOOL/INN_HAVE__BOOL/g' \
	       -e 's/HAVE_STDBOOL_H/INN_HAVE_STDBOOL_H/g' \
	       -e 's/config\.h/inn\/system.h/g' \
	    $(srcdir)/include/portable/stdbool.h > $@.tmp && mv $@.tmp $@

include/inn/system.h: include/config.h $(srcdir)/support/mksystem
	$(SHELL) $(srcdir)/support/mksystem $(AWK) include/config.h > $@.tmp
	mv $@.tmp $@

# Makefile.global owns the configured version and the operator's suffix.
# Read it with make so its assignments and command-line overrides agree.
include/inn/version.h: $(srcdir)/support/mkversion Makefile.global
	$(MAKE) -f Makefile.global -f "$(srcdir)/include/headers.mk" \
	    srcdir="$(srcdir)" write-version-header

.PHONY: write-version-header
write-version-header:
	(cd "$(srcdir)/support" && $(SHELL) ./mkversion "$(VERSION)" "$(VERSION_EXTRA)") \
	    > include/inn/version.h.tmp
	mv include/inn/version.h.tmp include/inn/version.h
