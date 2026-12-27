# wiimd's tests. Plain Ruby with no test framework, so the same file runs on CRuby
# (ruby test/all.rb) and compiled by Spinel. Network tests use loopback only.

require "socket"
require "net/http"
require_relative "../lib/wiimd"

include Wiimd

$failures = 0

def check(ok, what)
  return if ok
  $failures += 1
  puts "FAIL: #{what}"
end

def wait_until(seconds = 3.0)
  deadline = Time.now + seconds
  until yield
    return false if Time.now > deadline
    sleep 0.02
  end
  true
end

def get(url, range = nil, method = "GET")
  uri = URI.parse(url)
  http = Net::HTTP.new(uri.host, uri.port)
  request = method == "HEAD" ? Net::HTTP::Head.new(uri.path) : Net::HTTP::Get.new(uri.path)
  request["Range"] = range if range
  http.request(request)
end

DESCRIPTION = "<?xml version=\"1.0\"?><root xmlns=\"urn:schemas-upnp-org:device-1-0\"><device>" \
              "<friendlyName>WiiM Test</friendlyName><manufacturer>Linkplay</manufacturer>" \
              "<modelName>WiiM Mini</modelName><serviceList>" \
              "<service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType>" \
              "<controlURL>/upnp/control/rendercontrol1</controlURL></service>" \
              "<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType>" \
              "<controlURL>upnp/control/rendertransport1</controlURL></service>" \
              "</serviceList></device></root>"

# Answers like a renderer on loopback and records the SOAP actions it receives.
class FakeRenderer
  attr_reader :port, :actions, :last_uri
  attr_accessor :state, :rel_time

  def initialize
    @server = TCPServer.new("127.0.0.1", 0)
    @port = @server.addr[1]
    @actions = []
    @last_uri = ""
    @state = "PLAYING"
    @rel_time = "0:00:05"
    @running = true
    @thread = Thread.new { serve }
  end

  def location
    "http://127.0.0.1:#{@port}/description.xml"
  end

  def count(action)
    @actions.count { |a| a == action }
  end

  def close
    @running = false
    @thread.join
    @server.close
  end

  private

  def serve
    while @running
      next if IO.select([@server], nil, nil, 0.1).nil?
      client = @server.accept
      answer(client)
      client.close
    end
  end

  def answer(client)
    request_line = client.gets.to_s
    length = 0
    action = ""
    while (line = client.gets)
      line = line.chomp
      break if line.empty?
      name, value = line.split(":", 2)
      length = value.strip.to_i if name.downcase == "content-length"
      action = value.strip.delete("\"").split("#").last.to_s if name.downcase == "soapaction"
    end
    body = length > 0 ? client.read(length).to_s : ""
    reply = request_line.start_with?("GET") ? DESCRIPTION : soap_reply(action, body)
    client.write("HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: #{reply.bytesize}\r\n" \
                 "Connection: close\r\n\r\n#{reply}")
  end

  def soap_reply(action, body)
    @actions << action
    @last_uri = XML.text(body, "CurrentURI").to_s if action == "SetAVTransportURI"
    return "<s:Envelope><s:Body><CurrentTransportState>#{@state}</CurrentTransportState></s:Body></s:Envelope>" if action == "GetTransportInfo"
    return "<s:Envelope><s:Body><RelTime>#{@rel_time}</RelTime></s:Body></s:Envelope>" if action == "GetPositionInfo"
    return "<s:Envelope><s:Body><CurrentURI>#{XML.escape(@last_uri)}</CurrentURI></s:Body></s:Envelope>" if action == "GetMediaInfo"
    "<s:Envelope><s:Body/></s:Envelope>"
  end
end

def test_parsing
  r = HTTP.parse_range("bytes=10-19", 100)
  check(r.part? && r.first == 10 && r.last == 19, "a closed range")
  r = HTTP.parse_range("bytes=90-", 100)
  check(r.part? && r.first == 90 && r.last == 99, "an open range")
  r = HTTP.parse_range("bytes=-5", 100)
  check(r.part? && r.first == 95 && r.last == 99, "a suffix range")
  check(HTTP.parse_range("bytes=50-500", 100).last == 99, "a range past the end is cut")
  check(HTTP.parse_range("bytes=100-", 100).unsatisfiable?, "a range after the end")
  check(!HTTP.parse_range("bytes=0-1,5-6", 100).part?, "several ranges mean the whole file")
  check(!HTTP.parse_range(nil, 100).part?, "no header means the whole file")

  check(HTTP.resolve("http://h:1/a/desc.xml", "ctl") == "http://h:1/a/ctl", "a relative URL")
  check(HTTP.resolve("http://h:1/a/desc.xml", "/upnp/ctl") == "http://h:1/upnp/ctl", "a host-relative URL")
  check(HTTP.mime_type("/m/Song.FLAC") == "audio/flac", "the FLAC content type")
  check(HTTP.mime_type("/m/x.y/noext") == "application/octet-stream", "a file without an extension")

  reply = "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nLocation: http://h:2/d.xml\r\n\r\n"
  check(SSDP.location(reply) == "http://h:2/d.xml", "an SSDP LOCATION header")

  didl = UPnP.didl("http://h/t/x.flac", TrackMeta.new("A & B", "Artist", "Album", "audio/flac", 3725))
  check(didl.include?("A &amp; B"), "DIDL escapes the title")
  check(didl.include?("protocolInfo=\"http-get:*:audio/flac:*\""), "DIDL carries the content type")
  check(didl.include?("duration=\"1:02:05.000\""), "DIDL carries the duration")

  line = Protocol.escape("a\tb\nc\\d")
  check(!line.include?("\t") && Protocol.unescape(line) == "a\tb\nc\\d", "protocol escaping round-trips")
end

def test_description
  r = UPnP.parse_description(DESCRIPTION, "http://10.0.0.5:49152/description.xml")
  check(!r.nil? && r.name == "WiiM Test" && r.wiim?, "a WiiM description")
  check(!r.nil? && r.control_url == "http://10.0.0.5:49152/upnp/control/rendertransport1", "the AVTransport URL")
  check(UPnP.parse_description("<root><device/></root>", "http://h/").nil?, "a device without AVTransport")
  tv = Renderer.new("TV", "Acme", "T1", "http://10.0.0.9:1/d.xml", "http://10.0.0.9:1/c")
  check(Wiimd.choose_renderer([tv], "").nil?, "a TV is never picked without a hint")
  check(Wiimd.choose_renderer([tv, r], "") == r, "the WiiM is picked")
  check(Wiimd.choose_renderer([tv, r], "10.0.0.9") == tv, "the hinted renderer is picked")
end

def test_file_server(path)
  server = FileServer.new
  server.start("127.0.0.1", 0)
  url = server.publish(path)
  whole = get(url)
  check(whole.code == "200" && whole.body.length == 1000 && whole["Accept-Ranges"] == "bytes", "GET the whole file")
  part = get(url, "bytes=26-30")
  check(part.code == "206" && part.body == "abcde" && part["Content-Range"] == "bytes 26-30/1000", "GET a range")
  head = get(url, nil, "HEAD")
  check(head.code == "200" && head["Content-Length"] == "1000", "HEAD")
  check(get(url, "bytes=5000-").code == "416", "an unsatisfiable range")
  check(get("http://127.0.0.1:#{server.port}/t/0000.flac").code == "404", "an unknown token")
  check(get("http://127.0.0.1:#{server.port}#{path}").code == "404", "a path that was never published")
  server.stop
end

def test_controller(path)
  fake = FakeRenderer.new
  logs = []
  c = Controller.new(poll_interval: 0.05) { |m| logs << m }
  c.configure(fake.location, 0)
  c.play([Track.new(path, TrackMeta.new("Song", "Artist", "Album", "audio/flac", 0))])
  check(wait_until { fake.count("GetTransportInfo") >= 1 }, "the controller polls")
  check(fake.actions.first(2) == ["SetAVTransportURI", "Play"], "it loads the track, then plays")
  part = get(fake.last_uri, "bytes=0-2")
  check(part.code == "206" && part.body == "abc", "the URI it sent streams the file")
  c.shutdown
  check(fake.actions.last == "Stop", "shutdown stops the renderer")
  fake.close
end

# After a track ends the next one starts; a Stop pressed early on the WiiM ends the queue.
# The fake renderer was last seen 5 seconds into the track.
def test_queue_advance(path, duration, expect_next)
  fake = FakeRenderer.new
  c = Controller.new(poll_interval: 0.05) { |_m| nil }
  c.configure(fake.location, 0)
  meta = TrackMeta.new("Song", "", "", "audio/flac", duration)
  c.play([Track.new(path, meta), Track.new(path, meta)])
  check(wait_until { fake.count("GetPositionInfo") >= 1 }, "the renderer is seen playing")
  fake.state = "STOPPED"
  if expect_next
    check(wait_until { fake.count("SetAVTransportURI") == 2 }, "the next track starts")
  else
    check(wait_until { fake.count("GetMediaInfo") >= 1 }, "the controller checks the source")
    sleep 0.3
    check(fake.count("SetAVTransportURI") == 1, "a Stop on the WiiM ends the queue")
  end
  c.shutdown
  fake.close
end

path = "/tmp/wiimd-test-#{Process.pid}.flac"
File.write(path, (0...1000).map { |i| ("a".ord + i % 26).chr }.join)
test_parsing
test_description
test_file_server(path)
test_controller(path)
test_queue_advance(path, 0, true)    # unknown length
test_queue_advance(path, 8, true)    # 5 of 8 seconds: within the margin, so the track ended
test_queue_advance(path, 12, false)  # 5 of 12 seconds: stopped by hand (the case the WiiM Mini showed)
File.delete(path)
puts $failures == 0 ? "all checks passed" : "#{$failures} check(s) failed"
exit($failures == 0 ? 0 : 1)
