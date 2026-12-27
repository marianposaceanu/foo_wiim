# Finding renderers on the local network with an SSDP search, and the local address
# the renderer can reach us on.

require "socket"

module Wiimd
  module SSDP
    SEARCH = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n" \
             "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n"

    # Description URLs (LOCATION headers) of the MediaRenderers that answer.
    def self.search(seconds = 3.0)
      socket = UDPSocket.new
      2.times { socket.send(SEARCH, 0, "239.255.255.250", 1900) }
      found = []
      deadline = Time.now + seconds
      loop do
        left = deadline - Time.now
        break if left <= 0
        ready = IO.select([socket], nil, nil, left)
        break if ready.nil?
        reply = socket.recvfrom(2048)[0]
        location = location(reply)
        found << location if location && !found.include?(location)
      end
      found
    ensure
      socket&.close
    end

    def self.location(reply)
      reply.split("\r\n").each do |line|
        name, value = line.split(":", 2)
        return value.strip if value && name.strip.downcase == "location"
      end
      nil
    end

    # The local IPv4 address the system would use to reach host, or nil.
    # Connecting a UDP socket sends nothing; it only picks the route.
    def self.local_ip_for(host)
      socket = UDPSocket.new
      socket.connect(host, 9)
      socket.addr[3]
    rescue SystemCallError, SocketError
      nil
    ensure
      socket&.close
    end
  end
end
