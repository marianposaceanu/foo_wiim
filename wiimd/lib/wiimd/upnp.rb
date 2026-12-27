# The UPnP side: a renderer's device description, its AVTransport service (SOAP over
# HTTP) and the DIDL-Lite metadata that tells it what it is playing.

require "net/http"
require "uri"
require_relative "http"

module Wiimd
  class Error < StandardError; end

  class Renderer
    attr_reader :name, :manufacturer, :model, :location, :control_url

    def initialize(name, manufacturer, model, location, control_url)
      @name = name
      @manufacturer = manufacturer
      @model = model
      @location = location
      @control_url = control_url
    end

    def host
      URI.parse(@control_url).host.to_s
    end

    def wiim?
      id = "#{@manufacturer} #{@name} #{@model}".downcase
      id.include?("wiim") || id.include?("linkplay")
    end
  end

  # What a renderer shows about a track.
  class TrackMeta
    attr_reader :title, :artist, :album, :mime, :duration

    def initialize(title, artist, album, mime, duration)
      @title = title
      @artist = artist
      @album = album
      @mime = mime
      @duration = duration # seconds, 0 when unknown
    end
  end

  module XML
    def self.escape(s)
      s.gsub("&", "&amp;").gsub("<", "&lt;").gsub(">", "&gt;").gsub("\"", "&quot;").gsub("'", "&apos;")
    end

    def self.unescape(s)
      s.gsub("&lt;", "<").gsub("&gt;", ">").gsub("&quot;", "\"").gsub("&apos;", "'").gsub("&amp;", "&")
    end

    # Every element called `tag`, with any namespace prefix, as its inner text.
    # Device descriptions and SOAP replies are small and regular; this is all they need.
    def self.elements(xml, tag)
      found = []
      pos = 0
      while (open = xml.index("<", pos))
        pos = open + 1
        name_end = open + 1
        name_end += 1 while name_end < xml.length && !" \t\r\n/>".include?(xml[name_end])
        name = xml[(open + 1)...name_end]
        next unless name == tag || name.end_with?(":#{tag}")
        close_angle = xml.index(">", name_end)
        break if close_angle.nil?
        if xml[close_angle - 1] == "/" # <tag/>
          found << ""
          next
        end
        closing = xml.index("</#{name}>", close_angle)
        break if closing.nil?
        found << xml[(close_angle + 1)...closing]
        pos = closing
      end
      found
    end

    def self.text(xml, tag)
      first = elements(xml, tag).first
      first.nil? ? nil : unescape(first).strip
    end
  end

  module UPnP
    AVTRANSPORT = "urn:schemas-upnp-org:service:AVTransport:1"

    # Reads a device description; nil when it has no AVTransport service.
    def self.parse_description(xml, location)
      base = XML.text(xml, "URLBase").to_s
      base = location if base.empty?
      XML.elements(xml, "service").each do |service|
        next unless XML.text(service, "serviceType").to_s.include?(":AVTransport:")
        control = XML.text(service, "controlURL").to_s
        next if control.empty?
        return Renderer.new(XML.text(xml, "friendlyName").to_s, XML.text(xml, "manufacturer").to_s,
                            XML.text(xml, "modelName").to_s, location, HTTP.resolve(base, control))
      end
      nil
    end

    def self.fetch_renderer(location)
      uri = URI.parse(location)
      raise Error, "not an http URL: #{location}" unless uri.scheme == "http"
      http = Net::HTTP.new(uri.host, uri.port)
      http.open_timeout = 3
      http.read_timeout = 4
      response = http.request(Net::HTTP::Get.new(uri.path.empty? ? "/" : uri.path))
      raise Error, "#{location} answered HTTP #{response.code}" unless response.code == "200"
      parse_description(response.body.to_s, location) || raise(Error, "no AVTransport service at #{location}")
    rescue IOError, SystemCallError, Timeout::Error, SocketError => e
      raise Error, "#{location}: #{e.message}"
    end

    def self.didl(url, meta)
      item = "<dc:title>#{XML.escape(meta.title.empty? ? "Track" : meta.title)}</dc:title>"
      unless meta.artist.empty?
        artist = XML.escape(meta.artist)
        item += "<upnp:artist>#{artist}</upnp:artist><dc:creator>#{artist}</dc:creator>"
      end
      item += "<upnp:album>#{XML.escape(meta.album)}</upnp:album>" unless meta.album.empty?
      res = "<res protocolInfo=\"http-get:*:#{XML.escape(meta.mime)}:*\""
      if meta.duration > 0
        d = meta.duration
        res += format(" duration=\"%d:%02d:%02d.000\"", d / 3600, d / 60 % 60, d % 60)
      end
      "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" " \
        "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">" \
        "<item id=\"0\" parentID=\"-1\" restricted=\"1\">#{item}" \
        "<upnp:class>object.item.audioItem.musicTrack</upnp:class>#{res}>#{XML.escape(url)}</res></item></DIDL-Lite>"
    end

    def self.envelope(action, args)
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>" \
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" " \
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>" \
        "<u:#{action} xmlns:u=\"#{AVTRANSPORT}\"><InstanceID>0</InstanceID>#{args}</u:#{action}>" \
        "</s:Body></s:Envelope>"
    end
  end

  # Remote control for a renderer's AVTransport service.
  class AVTransport
    def initialize(control_url)
      @uri = URI.parse(control_url)
    end

    def set_uri(url, didl)
      call("SetAVTransportURI",
           "<CurrentURI>#{XML.escape(url)}</CurrentURI><CurrentURIMetaData>#{XML.escape(didl)}</CurrentURIMetaData>")
    end

    def play
      call("Play", "<Speed>1</Speed>")
    end

    def pause
      call("Pause")
    end

    def stop
      call("Stop")
    end

    # PLAYING, PAUSED_PLAYBACK, STOPPED, TRANSITIONING or NO_MEDIA_PRESENT.
    def transport_state
      XML.text(call("GetTransportInfo"), "CurrentTransportState").to_s
    end

    # Seconds into the current track (RelTime), or nil when the renderer doesn't say.
    def position
      parts = XML.text(call("GetPositionInfo"), "RelTime").to_s.split(":")
      return nil unless parts.length == 3
      parts[0].to_i * 3600 + parts[1].to_i * 60 + parts[2].to_f
    end

    # The URI the renderer has loaded, to tell whether it is still playing ours.
    def current_uri
      XML.text(call("GetMediaInfo"), "CurrentURI").to_s
    end

    private

    def call(action, args = "")
      http = Net::HTTP.new(@uri.host, @uri.port)
      http.open_timeout = 3
      http.read_timeout = 5
      request = Net::HTTP::Post.new(@uri.path)
      request["Content-Type"] = "text/xml; charset=\"utf-8\""
      request["SOAPACTION"] = "\"#{UPnP::AVTRANSPORT}##{action}\""
      request.body = UPnP.envelope(action, args)
      response = http.request(request)
      body = response.body.to_s
      return body if response.code == "200"
      why = XML.text(body, "errorDescription").to_s
      raise Error, "#{action} failed: HTTP #{response.code}#{why.empty? ? "" : " (#{why})"}"
    rescue IOError, SystemCallError, Timeout::Error, SocketError => e
      raise Error, "#{action}: #{e.message}"
    end
  end
end
