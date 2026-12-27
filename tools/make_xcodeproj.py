#!/usr/bin/env python3
"""Writes component/foo_wiim.xcodeproj from the SDK's foo_sample project.

Usage: tools/make_xcodeproj.py PATH/TO/SDK

Keeps the sample's build settings and the six link inputs (SDK, helpers, component client,
shared, pfc, Cocoa) and swaps the sample's sources for ours. Run it again after an SDK
update if the sample project changed.
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = ["main.cpp", "menus.cpp", "core/net.cpp", "core/http.cpp", "core/file_server.cpp",
           "core/upnp.cpp", "core/controller.cpp"]
HEADERS = ["component.h", "core/net.h", "core/http.h", "core/file_server.h", "core/upnp.h",
           "core/controller.h"]
KEEP_REFS = ("foo_sample.component", ".a */", "Cocoa.framework", "stdafx.h */",
             "foobar2000-mac-class-suffix.h */")


def oid(kind, name):
    return hashlib.md5(f"foo_wiim:{kind}:{name}".encode()).hexdigest()[:24].upper()


def section(text, name):
    m = re.search(rf"/\* Begin {name} section \*/\n(.*?)/\* End {name} section \*/", text, re.S)
    return m


def replace_section(text, name, body):
    m = section(text, name)
    return text[:m.start(1)] + body + text[m.end(1):]


def main(sdk):
    sample = os.path.join(sdk, "foobar2000/foo_sample/foo_sample.xcodeproj/project.pbxproj")
    text = open(sample, encoding="utf-8").read()

    build_files = [l for l in section(text, "PBXBuildFile").group(1).splitlines(True) if "in Frameworks" in l]
    refs = [l for l in section(text, "PBXFileReference").group(1).splitlines(True) if any(k in l for k in KEEP_REFS)]
    for f in SOURCES:
        build_files.append(f"\t\t{oid('build', f)} /* {os.path.basename(f)} in Sources */ = {{isa = PBXBuildFile; "
                           f"fileRef = {oid('ref', f)} /* {os.path.basename(f)} */; }};\n")
    for f in SOURCES + HEADERS:
        kind = "sourcecode.cpp.cpp" if f.endswith(".cpp") else "sourcecode.cpp.h"
        refs.append(f"\t\t{oid('ref', f)} /* {os.path.basename(f)} */ = {{isa = PBXFileReference; fileEncoding = 4; "
                    f"lastKnownFileType = {kind}; path = \"{f}\"; sourceTree = \"<group>\"; }};\n")
    text = replace_section(text, "PBXBuildFile", "".join(sorted(build_files)))
    text = replace_section(text, "PBXFileReference", "".join(sorted(refs)))

    # Main group: our files, then the sample's prefix headers, Products and Frameworks.
    groups = section(text, "PBXGroup").group(1)
    main_group = re.search(r"\t\t(\w+) = \{\n\t\t\tisa = PBXGroup;\n\t\t\tchildren = \(\n(.*?)\t\t\t\);", groups, re.S)
    kept = [l for l in main_group.group(2).splitlines(True)
            if any(k in l for k in ("stdafx.h", "mac-class-suffix", "/* Products */", "/* Frameworks */"))]
    ours = [f"\t\t\t\t{oid('ref', f)} /* {os.path.basename(f)} */,\n" for f in SOURCES + HEADERS]
    groups = groups[:main_group.start(2)] + "".join(ours + kept) + groups[main_group.end(2):]
    # Drop the sample's helpers-mac and Mac groups.
    groups = re.sub(r"\t\t\w+ /\* (helpers-mac|Mac) \*/ = \{.*?\n\t\t\};\n", "", groups, flags=re.S)
    text = replace_section(text, "PBXGroup", groups)

    sources = "".join(f"\t\t\t\t{oid('build', f)} /* {os.path.basename(f)} in Sources */,\n" for f in SOURCES)
    text = re.sub(r"(/\* Sources \*/ = \{\n\t\t\tisa = PBXSourcesBuildPhase;\n.*?files = \(\n).*?(\t\t\t\);)",
                  lambda m: m.group(1) + sources + m.group(2), text, flags=re.S)
    text = re.sub(r"(isa = PBXResourcesBuildPhase;\n.*?files = \(\n).*?(\t\t\t\);)",
                  lambda m: m.group(1) + m.group(2), text, flags=re.S)

    text = text.replace("com.foobar2000.foo-sample", "local.foo-wiim").replace("foo_sample", "foo_wiim")
    for gone in ("fooSample", "dsp_sample", "NSView+embed", "fooDecibelFormatter", "helpers-mac"):
        assert gone not in text, gone

    out = os.path.join(ROOT, "component/foo_wiim.xcodeproj")
    os.makedirs(os.path.join(out, "xcshareddata/xcschemes"), exist_ok=True)
    open(os.path.join(out, "project.pbxproj"), "w", encoding="utf-8").write(text)

    scheme = open(os.path.join(sdk, "foobar2000/foo_sample/foo_sample.xcodeproj/xcshareddata/xcschemes/"
                                    "foo_sample.xcscheme"), encoding="utf-8").read()
    open(os.path.join(out, "xcshareddata/xcschemes/foo_wiim.xcscheme"), "w", encoding="utf-8").write(
        scheme.replace("foo_sample", "foo_wiim"))

    ws = open(os.path.join(sdk, "foobar2000/foo_sample/foo_sample.xcworkspace/contents.xcworkspacedata"),
              encoding="utf-8").read()
    os.makedirs(os.path.join(ROOT, "component/foo_wiim.xcworkspace"), exist_ok=True)
    open(os.path.join(ROOT, "component/foo_wiim.xcworkspace/contents.xcworkspacedata"), "w",
         encoding="utf-8").write(ws.replace("foo_sample", "foo_wiim"))
    print("wrote", out)


if __name__ == "__main__":
    main(sys.argv[1])
