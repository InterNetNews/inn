##  INN's install modes, ownership, backups and configurable directories.
##  This makefile runs from the top of the build tree.
top = .
INSTALL = $(SHELL) $(srcdir)/support/install-sh -p
D = $(DESTDIR)

INSTDIRS      = $(PATHNEWS) $(PATHBIN) $(PATHAUTH) $(PATHAUTHRESOLV) \
		$(PATHAUTHPASSWD) $(PATHCONTROL) $(PATHFILTER) \
		$(PATHRNEWS) $(PATHDB) $(PATHHISTORY) $(PATHDOC) $(PATHETC) \
		$(PATHHTTP) \
		$(PATHLIB) $(PATHLIBPERL) $(PATHLIBPERL)/INN \
		$(PATHLIBPERL)/INN/Utils $(PATHDATASHARE) \
		$(PATHMAN) $(MAN1) $(MAN3) $(MAN3PM) $(MAN5) $(MAN8) \
		$(PATHSPOOL) \
		$(PATHTMP) $(PATHARCHIVE) $(PATHARTICLES) $(PATHINCOMING) \
		$(PATHINBAD) $(PATHTAPE) $(PATHOVERVIEW) $(PATHOUTGOING) \
		$(PATHLOG) $(PATHLOGOLD) $(PATHINCLUDE)

# install-sh -d can change the group and mode of an existing directory.
# On updates and partial installs only create missing directories.  Sort
# parents before children so install-sh gives each parent its own mode
# and group even when, for example, PATHTMP is below PATHRUN.
.PHONY: directories update-directories
directories update-directories:
	@set -e; dirs=$$(printf '%s\n' $(INSTDIRS) $(PATHINCLUDE)/inn $(PATHRUN) \
	    | LC_ALL=C sort -u); \
	for dir in $$dirs; do \
	    if test "$@" = update-directories && test -d "$(DESTDIR)$$dir"; then \
	        continue; \
	    fi; \
	    mode=0755; if test "$$dir" = "$(PATHRUN)"; then mode=0750; fi; \
	    $(SHELL) $(srcdir)/support/install-sh $(OWNER) -m $$mode -d "$(DESTDIR)$$dir"; \
	done

# Libraries must be installed before libtool relinks dependent executables.
program_areas = lib storage history authprogs backends control expire \
    frontends innd innfeed nnrpd scripts
install-programs:
	@set -e; for area in $(program_areas); do \
	    $(MAKE) -f Makefile.global -f "$(srcdir)/support/install.mk" install-$$area; \
	done

install-lib:
	$(LI_LPUB) lib/libinn.la "$D$(PATHLIB)/libinn.la"

install-storage:
	$(LI_LPUB) storage/libinnstorage.la "$D$(PATHLIB)/libinnstorage.la"
	@set -e; for f in $(storage_method_programs); do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-history:
	$(LI_LPUB) history/libinnhist.la "$D$(PATHLIB)/libinnhist.la"
	@set -e; for f in $(history_method_programs); do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-backends:
	@set -e; for f in backends/actsync backends/archive backends/batcher \
	    backends/buffchan backends/cvtbatch backends/inndf \
	    backends/innxbatch backends/innxmit backends/ninpaths \
	    backends/nntpget backends/shlock backends/shrinkfile; do \
	    $(LI_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in backends/overchan; do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in backends/actmerge backends/actsyncd backends/delayer \
	    backends/news2mail backends/nntpsend backends/send-ihave \
	    backends/send-uucp backends/sendinpaths backends/sendxbatches; do \
	    $(CP_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in backends/mod-active; do \
	    $(CP_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@if test "`$(WHOAMI)`" = root; then \
	    $(LI_SPRI) backends/innbind "$D$(PATHBIN)/innbind"; \
	else \
	    $(LI_XPRI) backends/innbind "$D$(PATHBIN)/innbind" && \
	        echo "Run make install-root to install innbind setuid root."; \
	fi

install-expire:
	@set -e; for f in expire/convdate expire/fastrm expire/grephistory; do \
	    $(LI_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in expire/expire expire/expireover expire/makedbz \
	    expire/makehistory expire/prunehistory; do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in expire/expirerm; do \
	    $(CP_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-frontends:
	@set -e; for f in frontends/getlist frontends/innconfval frontends/sm; do \
	    $(LI_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in frontends/ctlinnd frontends/ovdb_init frontends/ovdb_monitor \
	    frontends/ovdb_server frontends/ovdb_stat; do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in frontends/cnfsstat frontends/mailpost frontends/pullnews \
	    frontends/scanspool; do \
	    $(CP_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in frontends/cnfsheadconf; do \
	    $(CP_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in frontends/bunbatch frontends/c7unbatch frontends/gunbatch; do \
	    $(CP_XPUB) "$$f" "$D$(PATHRNEWS)/$${f##*/}"; done
	@set -e; for f in frontends/decode frontends/encode; do \
	    $(LI_XPUB) "$$f" "$D$(PATHRNEWS)/$${f##*/}"; done
	$(LI_INEWS) frontends/inews "$D$(PATHBIN)/inews"
	$(LI_RNEWS) frontends/rnews "$D$(PATHBIN)/rnews"

install-innd:
	@set -e; for f in innd/tinyleaf; do \
	    $(LI_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in innd/innd; do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-nnrpd:
	@set -e; for f in nnrpd/nnrpd; do \
	    $(LI_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-control:
	@set -e; for f in control/gencancel; do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in control/controlbatch control/controlchan control/docheckgroups \
	    control/perl-nocem control/pgpverify; do \
	    $(CP_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-innfeed:
	@set -e; for f in innfeed/innfeed; do \
	    $(LI_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in innfeed/procbatch; do \
	    $(CP_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-scripts:
	@set -e; for f in scripts/innmail scripts/innreport scripts/simpleftp; do \
	    $(CP_XPUB) "$$f" "$D$(PATHBIN)/$${f##*/}"; done
	@set -e; for f in scripts/inncheck scripts/innstat scripts/innupgrade \
	    scripts/innwatch scripts/news.daily scripts/rc.news \
	    scripts/scanlogs scripts/tally.control scripts/writelog; do \
	    $(CP_XPRI) "$$f" "$D$(PATHBIN)/$${f##*/}"; done

install-authprogs:
	@set -e; for f in authprogs/domain authprogs/ident; do \
	    $(LI_XPUB) "$$f" "$D$(PATHAUTHRESOLV)/$${f##*/}"; done
	@set -e; for f in authprogs/ckpasswd authprogs/radius $(KRB5_AUTH:auth_krb5=authprogs/auth_krb5); do \
	    $(LI_XPUB) "$$f" "$D$(PATHAUTHPASSWD)/$${f##*/}"; done

install-root:
	$(SHELL) $(srcdir)/support/install-sh $(OWNER) -m 0755 -d "$D$(PATHBIN)"
	$(LI_SPRI) backends/innbind "$D$(PATHBIN)/innbind"

# Each release has both generated and checked-in headers and documentation.
# Prefer the build copy when a source release also supplies the generated file.
install-data: install-include install-perl install-doc install-control-data install-scripts-data

install-include:
	@set -e; for h in "$(srcdir)"/include/inn/*.h include/inn/*.h; do echo "$${h##*/}"; done \
	    | sort -u | while read -r f; do \
	    h=include/inn/$$f; test -f "$$h" || h=$(srcdir)/$$h; \
	    $(CP_RPUB) "$$h" "$D$(PATHINCLUDE)/inn/$$f"; \
	done

install-control-data:
	@set -e; for f in $(srcdir)/control/modules/*.pl; do \
	    $(CP_RPUB) "$$f" "$D$(PATHCONTROL)/$${f##*/}"; \
	done

install-scripts-data:
	@set -e; for f in innreport-display.conf innreport_inn.pm innshellvars \
	        innshellvars.pl innshellvars.tcl; do \
	    s=scripts/$$f; test -f "$$s" || s=$(srcdir)/$$s; \
	    $(CP_RPUB) "$$s" "$D$(PATHLIB)/$$f"; \
	done

install-perl:
	@set -e; for f in INN/Config.pm INN/Utils/Shlock.pm INN/Utils/Syslog.pm \
	        INN/ovsqlite_client.pm; do \
	    s=perl/$$f; test -f "$$s" || s=$(srcdir)/$$s; \
	    $(CP_RPUB) "$$s" "$D$(PATHLIBPERL)/$$f"; \
	done

install-doc: install-manuals
	@set -e; for f in CONTRIBUTORS HACKING INSTALL LICENSE NEWS README TODO \
	        doc/GPL doc/config-design doc/config-semantics doc/config-syntax \
	        doc/external-auth doc/history doc/history-innfeed doc/hook-perl \
	        doc/hook-python doc/sample-control; do \
	    s=$$f; test -f "$$s" || s=$(srcdir)/$$s; \
	    $(CP_RPUB) "$$s" "$D$(PATHDOC)/$${f##*/}"; \
	done
	@if test -f "$(srcdir)/README.snapshot"; then \
	    $(CP_RPUB) "$(srcdir)/README.snapshot" "$D$(PATHDOC)/README.snapshot"; \
	fi

SEC1	= convdate.1 fastrm.1 gencancel.1 getlist.1 \
	grephistory.1 inews.1 \
	innconfval.1 innmail.1 nntpget.1 pgpverify.1 pullnews.1 rnews.1 \
	shrinkfile.1 simpleftp.1

SEC3	= libinn.3 libinn_clientlib.3 libinn_dbz.3 libinn_inndcomm.3 \
	libinn_list.3 libinn_qio.3 libinn_tst.3 libinn_uwildmat.3 \
	libinnauth.3 libinnhist.3 libinnstorage.3

SEC3PM	= INN__Config.3pm \
	INN__Utils__Shlock.3pm INN__Utils__Syslog.3pm INN__ovsqlite_client.3pm

SEC5	= active.5 active.times.5 buffindexed.conf.5 control.ctl.5 \
	cycbuff.conf.5 distrib.pats.5 distributions.5 expire.ctl.5 \
	hissqlite.5 history.5 incoming.conf.5 \
	inn.conf.5 innfeed.conf.5 innreport.conf.5 inn-secrets.conf.5 \
	innwatch.ctl.5 moderators.5 motd.news.5 \
	newsfeeds.5 newsgroups.5 newslog.5 nnrpd.track.5 nntpsend.ctl.5 ovdb.5 \
	ovsqlite.5 passwd.nntp.5 inn-radius.conf.5 readers.conf.5 \
	storage.conf.5 subscriptions.5

SEC8	= actmerge.8 actsync.8 archive.8 batcher.8 buffchan.8 ckpasswd.8 \
	cnfsheadconf.8 cnfsstat.8 controlbatch.8 controlchan.8 ctlinnd.8 \
	cvtbatch.8 \
	delayer.8 docheckgroups.8 domain.8 expire.8 expireover.8 expirerm.8 \
	hissqlite-convert.8 hissqlite-util.8 ident.8 \
	innbind.8 inncheck.8 innd.8 inndf.8 innfeed.8 innreport.8 innstat.8 \
	innupgrade.8 innwatch.8 innxbatch.8 innxmit.8 mailpost.8 makedbz.8 \
	makehistory.8 mod-active.8 news.daily.8 news2mail.8 ninpaths.8 \
	nnrpd.8 nntpsend.8 ovdb_init.8 ovdb_monitor.8 ovdb_server.8 \
	ovdb_stat.8 overchan.8 ovsqlite-server.8 ovsqlite-util.8 perl-nocem.8 \
	procbatch.8 prunehistory.8 radius.8 rc.news.8 \
	scanlogs.8 scanspool.8 send-ihave.8 send-uucp.8 sendinpaths.8 shlock.8 \
	sm.8 tally.control.8 tdx-util.8 tinyleaf.8 writelog.8

install-manuals: install-man1 install-man3 install-man3pm install-man5 install-man8

install-man1:
	set -e; for M in $(SEC1) ; do \
	    p=doc/man/$$M; test -f "$$p" || p=$(srcdir)/$$p; \
	    $(CP_MAN) "$$p" $D$(MAN1)/$$M ; \
	done

install-man3:
	set -e; for M in $(SEC3) ; do \
	    p=doc/man/$$M; test -f "$$p" || p=$(srcdir)/$$p; \
	    $(CP_MAN) "$$p" $D$(MAN3)/$$M ; \
	done

# Use __ in build targets because make treats colons as rule separators.
# Restore the Perl module's :: separators when installing the man page.
install-man3pm:
	@set -e; for m in $(SEC3PM); do \
	    p=doc/man/$$m; test -f "$$p" || p=$(srcdir)/$$p; \
	    name=`echo "$${m%.3pm}" | $(SED) 's/__/::/g'`; \
	    $(CP_MAN) "$$p" "$D$(MAN3PM)/$$name.$(MAN3PM_EXT)"; \
	done

# We also create symbolic links between config files and programs.
# We try to use relative symbolic links, when possible.  As '-ef' is
# not required by POSIX, we make absolute symbolic links before this
# test, in case it fails.
install-man5:
	set -e; for M in $(SEC5) ; do \
	    p=doc/man/$$M; test -f "$$p" || p=$(srcdir)/$$p; \
	    $(CP_MAN) "$$p" $D$(MAN5)/$$M ; \
	done
	rm -f $D$(MAN5)/hisv6.5 $D$(MAN5)/motd.innd.5 $D$(MAN5)/motd.nnrpd.5
	$(LN_S) history.5 $D$(MAN5)/hisv6.5
	$(LN_S) motd.news.5 $D$(MAN5)/motd.innd.5
	$(LN_S) motd.news.5 $D$(MAN5)/motd.nnrpd.5
	rm -f $D$(MAN5)/localgroups.5 $D$(MAN5)/nocem.ctl.5
	$(LN_S) $(MAN8)/docheckgroups.8 $D$(MAN5)/localgroups.5
	$(LN_S) $(MAN8)/perl-nocem.8 $D$(MAN5)/nocem.ctl.5
	if [ $D$(MAN5)/../man8 -ef $D$(MAN8) ] ; then \
	    rm -f $D$(MAN5)/localgroups.5 $D$(MAN5)/nocem.ctl.5 ; \
	    $(LN_S) ../man8/docheckgroups.8 $D$(MAN5)/localgroups.5 ; \
	    $(LN_S) ../man8/perl-nocem.8 $D$(MAN5)/nocem.ctl.5 ; \
	fi

# auth_krb5 is conditionally compiled, so handle it specially.  actsync(8)
# also covers actsyncd.
install-man8:
	set -e; for M in $(SEC8) ; do \
	    p=doc/man/$$M; test -f "$$p" || p=$(srcdir)/$$p; \
	    $(CP_MAN) "$$p" $D$(MAN8)/$$M ; \
	done
	rm -f $D$(MAN8)/actsyncd.8
	$(LN_S) actsync.8 $D$(MAN8)/actsyncd.8
	rm -f $D$(MAN8)/inpaths.8
	$(LN_S) ninpaths.8 $D$(MAN8)/inpaths.8
	rm -f $D$(MAN8)/sendxbatches.8
	$(LN_S) innxbatch.8 $D$(MAN8)/sendxbatches.8
	if [ x"$(KRB5_AUTH)" != x ] ; then \
	    p=doc/man/auth_krb5.8; test -f "$$p" || p=$(srcdir)/$$p; \
	    $(CP_MAN) "$$p" $D$(MAN8)/auth_krb5.8 ; \
	fi

# Run this before installing anything.  An active imapfeed channel would
# otherwise cause innd to keep restarting the missing program.
.PHONY: update-newsfeeds
update-newsfeeds:
	@if test -f "$D$(PATHETC)/newsfeeds"; then \
	    $(PERL) -Tw scripts/innupgrade -f "$D$(PATHETC)/newsfeeds"; \
	fi

update: install-programs install-data
	@set -e; for dir in $(PATHAUTHPASSWD) $(PATHBIN) $(PATHCONTROL) $(PATHDOC) \
	        $(PATHETC) $(PATHFILTER) $(PATHINCLUDE)/inn $(MAN1) $(MAN3) $(MAN5) $(MAN8); do \
	    $(PERL) -Tw "$D$(PATHBIN)/innupgrade" "$D$$dir"; \
	done
	@if test -f "$D$(PATHBIN)/imapfeed" && test -x "$D$(PATHBIN)/imapfeed"; then \
	    mv -f "$D$(PATHBIN)/imapfeed" "$D$(PATHBIN)/imapfeed.OLD"; \
	fi
	@if test -L "$D$(MAN8)/imapfeed.8"; then \
	    rm -f "$D$(MAN8)/imapfeed.8"; \
	fi

##  Install a certificate for TLS/SSL support.
cert:
	umask 077 ; \
	$(SSLBIN) req -new -x509 -nodes \
	    -out $(DESTDIR)$(PATHETC)/cert.pem -days 366 \
	    -keyout $(DESTDIR)$(PATHETC)/key.pem
	@ME=`$(WHOAMI)` ; \
	if [ x"$$ME" = xroot ] ; then \
	    chown $(RUNASUSER) $(DESTDIR)$(PATHETC)/cert.pem ; \
	    chgrp $(RUNASGROUP) $(DESTDIR)$(PATHETC)/cert.pem ; \
	    chown $(RUNASUSER) $(DESTDIR)$(PATHETC)/key.pem ; \
	    chgrp $(RUNASGROUP) $(DESTDIR)$(PATHETC)/key.pem ; \
	fi
	chmod 640 $(DESTDIR)$(PATHETC)/cert.pem
	chmod 600 $(DESTDIR)$(PATHETC)/key.pem
