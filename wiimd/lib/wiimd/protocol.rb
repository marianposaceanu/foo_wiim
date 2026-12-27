# The commands foobar2000 sends on wiimd's standard input, one per line, with fields
# separated by tabs. Inside a field, \t, \n and \\ stand for a tab, a newline and a
# backslash.
#
#   configure <target> <port>                       settings, before each action
#   track <path> <title> <artist> <album> <seconds> adds a track to the next batch
#   play | enqueue                                  plays the batch, or adds it to the queue
#   pause | next | stop | reconnect                 the Playback > WiiM menu
#   quit                                            same as closing standard input

require_relative "controller"

module Wiimd
  class Protocol
    def initialize(controller, &log)
      @controller = controller
      @log = log
      @batch = []
    end

    # Runs one line. Returns false when it asks wiimd to quit.
    def handle(line)
      fields = line.chomp.split("\t", -1).map { |field| Protocol.unescape(field) }
      case fields[0]
      when "configure" then @controller.configure(fields[1].to_s.strip, fields[2].to_i)
      when "track" then @batch << track(fields)
      when "play" then @controller.play(take_batch)
      when "enqueue" then @controller.enqueue(take_batch)
      when "pause" then @controller.pause_resume
      when "next" then @controller.next_track
      when "stop" then @controller.stop
      when "reconnect" then @controller.reconnect
      when "quit" then return false
      when nil, "" then nil
      else @log.call("Ignored an unknown command: #{fields[0]}")
      end
      true
    end

    def self.escape(text)
      out = +""
      text.each_char do |c|
        out << (c == "\\" ? "\\\\" : c == "\t" ? "\\t" : c == "\n" ? "\\n" : c)
      end
      out
    end

    def self.unescape(text)
      return text unless text.include?("\\")
      out = +""
      i = 0
      while i < text.length
        c = text[i]
        if c == "\\" && i + 1 < text.length
          n = text[i + 1]
          out << (n == "t" ? "\t" : n == "n" ? "\n" : n)
          i += 2
        else
          out << c
          i += 1
        end
      end
      out
    end

    private

    def track(fields)
      path = fields[1].to_s
      title = fields[2].to_s
      title = File.basename(path, ".*") if title.empty? # untagged files show their name
      meta = TrackMeta.new(title, fields[3].to_s, fields[4].to_s, HTTP.mime_type(path), fields[5].to_i)
      Track.new(path, meta)
    end

    def take_batch
      batch = @batch
      @batch = []
      batch
    end
  end
end
