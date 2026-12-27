#!/usr/bin/env ruby
# frozen_string_literal: true

# Writes component/foo_wiim.xcodeproj from the SDK's foo_sample project.
#
# Usage: tools/make_xcodeproj.rb PATH/TO/SDK
#
# Keeps the sample's build settings and the six link inputs (SDK, helpers, component client,
# shared, pfc, Cocoa) and swaps the sample's sources for ours. Run it again after an SDK
# update if the sample project changed.

require "digest"
require "fileutils"

ROOT = File.expand_path("..", __dir__)
SOURCES = %w[main.cpp menus.cpp helper.cpp].freeze
HEADERS = %w[component.h helper.h].freeze
KEEP_REFS = ["foo_sample.component", ".a */", "Cocoa.framework", "stdafx.h */",
             "foobar2000-mac-class-suffix.h */"].freeze

# A stable 24-character object id, so the project doesn't change between runs.
def oid(kind, name) = Digest::MD5.hexdigest("foo_wiim:#{kind}:#{name}")[0, 24].upcase

def section(text, name)
  text.match(%r{/\* Begin #{name} section \*/\n(.*?)/\* End #{name} section \*/}m) or abort "no #{name} section"
end

def replace_section(text, name, body)
  m = section(text, name)
  text[0...m.begin(1)] + body + text[m.end(1)..]
end

# The SDK's files have Windows line endings; the generated project uses Unix ones.
def read(path) = File.read(path, encoding: "utf-8").gsub("\r\n", "\n")
def write(path, text) = File.write(path, text, encoding: "utf-8")

sdk = ARGV[0] or abort "usage: tools/make_xcodeproj.rb PATH/TO/SDK"
sample_dir = File.join(sdk, "foobar2000/foo_sample")
text = read(File.join(sample_dir, "foo_sample.xcodeproj/project.pbxproj"))

build_files = section(text, "PBXBuildFile")[1].lines.select { |l| l.include?("in Frameworks") }
refs = section(text, "PBXFileReference")[1].lines.select { |l| KEEP_REFS.any? { |k| l.include?(k) } }
SOURCES.each do |f|
  build_files << "\t\t#{oid("build", f)} /* #{File.basename(f)} in Sources */ = {isa = PBXBuildFile; " \
                 "fileRef = #{oid("ref", f)} /* #{File.basename(f)} */; };\n"
end
(SOURCES + HEADERS).each do |f|
  kind = f.end_with?(".cpp") ? "sourcecode.cpp.cpp" : "sourcecode.cpp.h"
  refs << "\t\t#{oid("ref", f)} /* #{File.basename(f)} */ = {isa = PBXFileReference; fileEncoding = 4; " \
          "lastKnownFileType = #{kind}; path = \"#{f}\"; sourceTree = \"<group>\"; };\n"
end
text = replace_section(text, "PBXBuildFile", build_files.sort.join)
text = replace_section(text, "PBXFileReference", refs.sort.join)

# Main group: our files, then the sample's prefix headers, Products and Frameworks.
groups = section(text, "PBXGroup")[1]
main_group = groups.match(/\t\t(\w+) = \{\n\t\t\tisa = PBXGroup;\n\t\t\tchildren = \(\n(.*?)\t\t\t\);/m) or abort "no main group"
kept = main_group[2].lines.select do |l|
  ["stdafx.h", "mac-class-suffix", "/* Products */", "/* Frameworks */"].any? { |k| l.include?(k) }
end
ours = (SOURCES + HEADERS).map { |f| "\t\t\t\t#{oid("ref", f)} /* #{File.basename(f)} */,\n" }
groups = groups[0...main_group.begin(2)] + (ours + kept).join + groups[main_group.end(2)..]
# Drop the sample's helpers-mac and Mac groups.
groups = groups.gsub(%r{\t\t\w+ /\* (helpers-mac|Mac) \*/ = \{.*?\n\t\t\};\n}m, "")
text = replace_section(text, "PBXGroup", groups)

sources = SOURCES.map { |f| "\t\t\t\t#{oid("build", f)} /* #{File.basename(f)} in Sources */,\n" }.join
text = text.gsub(%r{(/\* Sources \*/ = \{\n\t\t\tisa = PBXSourcesBuildPhase;\n.*?files = \(\n).*?(\t\t\t\);)}m) do
  Regexp.last_match(1) + sources + Regexp.last_match(2)
end
text = text.gsub(/(isa = PBXResourcesBuildPhase;\n.*?files = \(\n).*?(\t\t\t\);)/m) do
  Regexp.last_match(1) + Regexp.last_match(2)
end

text = text.gsub("com.foobar2000.foo-sample", "local.foo-wiim").gsub("foo_sample", "foo_wiim")
%w[fooSample dsp_sample NSView+embed fooDecibelFormatter helpers-mac].each do |gone|
  abort "the sample's #{gone} is still in the project" if text.include?(gone)
end

out = File.join(ROOT, "component/foo_wiim.xcodeproj")
FileUtils.mkdir_p(File.join(out, "xcshareddata/xcschemes"))
write(File.join(out, "project.pbxproj"), text)

scheme = read(File.join(sample_dir, "foo_sample.xcodeproj/xcshareddata/xcschemes/foo_sample.xcscheme"))
write(File.join(out, "xcshareddata/xcschemes/foo_wiim.xcscheme"), scheme.gsub("foo_sample", "foo_wiim"))

workspace = read(File.join(sample_dir, "foo_sample.xcworkspace/contents.xcworkspacedata"))
FileUtils.mkdir_p(File.join(ROOT, "component/foo_wiim.xcworkspace"))
write(File.join(ROOT, "component/foo_wiim.xcworkspace/contents.xcworkspacedata"), workspace.gsub("foo_sample", "foo_wiim"))
puts "wrote #{out}"
