# Emit ordinary make prerequisites for one-to-one source transformations.
# The release manifest lists the templates, manual sections, and test data.
NR <= 2 || /\(Directory\)$/ { next }
{
    path = $1
    if (path ~ /\.in$/ && path ~ /^(backends|contrib|control|expire|frontends|history|innfeed|perl|samples|scripts|storage|tests)\//) {
        target = path
        sub(/\.in$/, "", target)
        print target ": $(srcdir)/" path
    }
    if (path ~ /^doc\/pod\/.*\.pod$/)
        pod[path] = 1
    if (path ~ /^doc\/man\/.*\.[1358]$/)
        manual[++manual_count] = path
    if (path ~ /^tests\/data\// || path ~ /^tests\/.*\.pm$/)
        fixture[++fixture_count] = path
}
END {
    for (i = 1; i <= manual_count; i++) {
        source = manual[i]
        sub(/^doc\/man\//, "doc/pod/", source)
        sub(/\.[1358]$/, ".pod", source)
        if (source in pod)
            print manual[i] ": $(srcdir)/" source
    }

    print "\nif SEPARATE_BUILD"
    print "build_fixtures ="
    for (i = 1; i <= fixture_count; i++) {
        target = "$(abs_top_builddir)/" fixture[i]
        print "build_fixtures += " target
        print target ": $(srcdir)/" fixture[i]
    }
    print "endif"
}
