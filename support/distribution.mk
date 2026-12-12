##  Stage the files in MANIFEST and clear the prerelease label for a final
##  release.  For a beta or release candidate, RELEASENUMBER supplies the
##  label.  Snapshots use the date.  Both include their own README.
##  Give all files the same timestamp so make sees shipped generated files
##  as up to date with their inputs.

TARDIR = inn-$(VERSION)$(RELEASENUMBER)
TARFILE = $(TARDIR).tar
SNAPDIR = inn-$(SNAPSHOT)-$(SNAPDATE)
release snapshot:
	@set -e; \
	if test "$@" = snapshot; then \
	    name="$(SNAPDIR)"; file="$$name.tar.gz"; extra="$(SNAPDATE) snapshot"; readme=README.snapshot; \
	else \
	    name="$(TARDIR)"; file="$(TARFILE).gz"; extra=; readme=; \
	    if test -n "$(RELEASENUMBER)"; then extra="$(RELEASENUMBER) version"; readme=README.$(RELEASEEXTENSION); fi; \
	fi; stage=$$(mktemp -d ./inn-dist.XXXXXXXX); \
	trap 'rm -rf "$$stage"' 0; \
	tree="$$stage/$$name"; mkdir "$$tree"; \
	sed '1,2d' "$(srcdir)/MANIFEST" > "$$stage/files"; \
	while read -r path description; do \
	    case "$$description" in \
	        *'(Directory)') mkdir -p "$$tree/$$path";; \
	        *) input=$$path; test -f "$$input" || input="$(srcdir)/$$path"; \
	           cp -p "$$input" "$$tree/$$path";; \
	    esac; \
	done < "$$stage/files"; \
	if test -n "$$readme"; then \
	    input="$$readme"; test -f "$$input" || input="$(srcdir)/$$input"; \
	    cp "$$input" "$$tree/"; \
	fi; \
	sed "s/= prerelease/= $$extra/" "$(srcdir)/Makefile.global.in" \
	    > "$$tree/Makefile.global.in"; \
	stamp=$$(date +%Y%m%d%H%M.%S); \
	find "$$tree" -type f -exec touch -t "$$stamp" {} +; \
	(cd "$$stage" && tar cf package.tar "$$name"); \
	$(GZIP) -9 "$$stage/package.tar"; \
	mv "$$stage/package.tar.gz" "$$file"

check-manifest:
	$(SED) -e 1,2d -e 's/ .*//' "$(srcdir)/MANIFEST" > LIST.manifest
	$(PERL) "$(srcdir)/support/mkmanifest" "$(srcdir)" "." > LIST.real
	diff -u LIST.manifest LIST.real
