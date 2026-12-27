# An HTTP server that streams only the files it was told to publish, each under a
# random URL. Renderers ask for byte ranges to seek, so it answers Range requests.

require "socket"
require_relative "http"
require_relative "native" if RUBY_ENGINE == "spinel"

module Wiimd
  class FileServer
    # A paused renderer stops reading. Keep its stream open this long.
    PAUSE_LIMIT = 3 * 60 * 60
    DLNA_HEADERS = "transferMode.dlna.org: Streaming\r\n" \
                   "contentFeatures.dlna.org: DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000\r\n"

    attr_reader :host, :port

    def initialize
      @files = {}
      @clients = []
      @lock = Mutex.new
      @server = nil
      @running = false
      @host = ""
      @port = 0
      @acceptor = nil
    end

    def running?
      @running
    end

    # Listens on host:port; port 0 picks a free port.
    def start(host, port = 0)
      return if @running
      server = TCPServer.new(host, port)
      @server = server
      @host = host
      @port = server.addr[1]
      @running = true
      @acceptor = Thread.new { accept_loop(server) }
    end

    def stop
      return unless @running
      @running = false
      @acceptor&.join
      @server&.close
      @server = nil
      # Ends streams in progress; their threads see the closed socket and finish.
      @lock.synchronize { @clients.each { |c| c.close unless c.closed? } }
    end

    # Makes path reachable and returns its URL: http://ip:port/t/<token>.<ext>
    def publish(path)
      token = Random.rand(1 << 62).to_s(16) + Random.rand(1 << 62).to_s(16)
      @lock.synchronize { @files[token] = path }
      ext = HTTP.extension(path)
      "http://#{@host}:#{@port}/t/#{token}#{ext.empty? ? "" : ".#{ext}"}"
    end

    def clear
      @lock.synchronize { @files.clear }
    end

    private

    def accept_loop(server)
      while @running
        ready = IO.select([server], nil, nil, 0.25)
        next if ready.nil?
        client = server.accept
        @lock.synchronize { @clients << client }
        Thread.new { serve(client) }
      end
    rescue IOError, SystemCallError
      nil
    end

    def serve(client)
      request_line = client.gets
      return if request_line.nil?
      range_header = nil
      while (line = client.gets)
        line = line.chomp
        break if line.empty?
        name, value = line.split(":", 2)
        range_header = value.strip if value && name.strip.downcase == "range"
      end
      respond(client, request_line.split(" "), range_header)
    rescue IOError, SystemCallError
      nil
    ensure
      @lock.synchronize { @clients.delete(client) }
      client.close unless client.closed?
    end

    def respond(client, parts, range_header)
      method = parts[0].to_s
      target = parts[1].to_s
      return simple(client, 405, "Method Not Allowed", "Allow: GET, HEAD\r\n") unless method == "GET" || method == "HEAD"
      return simple(client, 404, "Not Found") unless target.start_with?("/t/")
      token = target[3..].split(".").first.to_s
      path = @lock.synchronize { @files[token] }
      return simple(client, 404, "Not Found") if path.nil? || !File.file?(path)

      size = File.size(path)
      range = HTTP.parse_range(range_header, size)
      if range.unsatisfiable?
        return simple(client, 416, "Range Not Satisfiable", "Content-Range: bytes */#{size}\r\n")
      end
      length = size == 0 ? 0 : range.length
      head = range.part? ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n"
      head += "Content-Type: #{HTTP.mime_type(path)}\r\nContent-Length: #{length}\r\n" \
              "Accept-Ranges: bytes\r\nConnection: close\r\n" + DLNA_HEADERS
      head += "Content-Range: bytes #{range.first}-#{range.last}/#{size}\r\n" if range.part?
      client.write(head + "\r\n")
      stream(client, path, range.first, length) if method == "GET" && length > 0
    end

    def simple(client, code, reason, extra = "")
      client.write("HTTP/1.1 #{code} #{reason}\r\nContent-Length: 0\r\nConnection: close\r\n#{extra}\r\n")
    end

    def stream(client, path, offset, length)
      if RUBY_ENGINE == "spinel"
        File.open(path, "rb") do |file|
          waited = 0
          while length > 0 && @running
            sent = Native.wiimd_copy_chunk(client.fileno, file.fileno, offset, length)
            break if sent < 0
            if sent == 0
              writable = IO.select(nil, [client], nil, 30)
              waited = writable.nil? ? waited + 30 : 0
              break if waited >= PAUSE_LIMIT
            else
              offset += sent
              length -= sent
            end
          end
        end
      else
        File.open(path, "rb") { |file| IO.copy_stream(file, client, length, offset) }
      end
    end
  end
end
