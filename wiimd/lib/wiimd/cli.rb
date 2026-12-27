# wiimd's command line. foobar2000 starts it with no arguments; the other commands
# are for trying it from a terminal.

require_relative "protocol"

module Wiimd
  VERSION = "0.2.0"

  module CLI
    USAGE = <<~TEXT
      usage: wiimd                       read commands on standard input (what foobar2000 does)
             wiimd discover              list the UPnP renderers on the network
             wiimd play TARGET FILE...   play files; TARGET is "" (find a WiiM), an IP or a URL
             wiimd serve FILE [IP]       serve one file and print its URL
             wiimd version
    TEXT

    def self.run(args)
      case args[0]
      when nil then daemon
      when "discover" then discover
      when "play" then args.length >= 3 ? play(args[1], args[2..]) : usage
      when "serve" then args.length >= 2 ? serve(args[1], args[2] || "127.0.0.1") : usage
      when "version", "--version" then version
      else usage
      end
    end

    def self.daemon
      $stdout.sync = true
      controller = Controller.new { |message| puts message }
      protocol = Protocol.new(controller) { |message| puts message }
      while (line = $stdin.gets)
        break unless protocol.handle(line)
      end
      controller.shutdown
      0
    end

    def self.discover
      SSDP.search.each do |location|
        begin
          r = UPnP.fetch_renderer(location)
          puts "#{r.name} | #{r.manufacturer} #{r.model} | #{location}"
        rescue Error => e
          puts "(unusable) #{e.message}"
        end
      end
      0
    end

    def self.play(target, paths)
      $stdout.sync = true
      controller = Controller.new { |message| puts message }
      controller.configure(target, 0)
      tracks = paths.map do |path|
        Track.new(path, TrackMeta.new(File.basename(path, ".*"), "", "", HTTP.mime_type(path), 0))
      end
      controller.play(tracks)
      puts "Ctrl-C stops playback."
      wait_for_interrupt
      controller.shutdown
      0
    end

    def self.serve(path, ip)
      $stdout.sync = true
      server = FileServer.new
      server.start(ip, 0)
      puts server.publish(path)
      wait_for_interrupt
      server.stop
      0
    end

    def self.version
      puts "wiimd #{VERSION}"
      0
    end

    def self.usage
      $stderr.puts USAGE
      2
    end

    def self.wait_for_interrupt
      loop { sleep 1 }
    rescue Interrupt
      nil
    end
  end
end
