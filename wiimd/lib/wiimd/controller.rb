# Plays a queue of local files on a renderer. Commands go through a queue to one worker
# thread, so callers never wait on the network and the state needs no locks.

require_relative "file_server"
require_relative "ssdp"
require_relative "upnp"

module Wiimd
  class Track
    attr_reader :path, :meta

    def initialize(path, meta)
      @path = path
      @meta = meta
    end
  end

  class Command
    attr_reader :name, :tracks, :target, :port

    def initialize(name, tracks = [], target = "", port = 0)
      @name = name
      @tracks = tracks
      @target = target
      @port = port
    end
  end

  class Controller
    # A track that stops more than this many seconds before its end was stopped by hand.
    STOP_MARGIN = 4
    # target: "" finds a WiiM by SSDP; otherwise an IP address, a host name or a
    # description URL. port: the file server's port, 0 for any free one.
    def initialize(poll_interval: 1.0, start_timeout: 20.0, &log)
      @log = log
      @poll_interval = poll_interval
      @start_timeout = start_timeout
      @commands = Queue.new
      @closed = false

      # Worker-thread state.
      @target = ""
      @port = 0
      @server = FileServer.new
      @renderer = nil
      @avt = nil
      @queue = []
      @index = 0
      @current_url = ""
      @active = false
      @paused = false
      @seen_playing = false
      @poll_failures = 0
      @started_at = Time.now.to_f
      @last_poll = @started_at
      @played = 0.0
      @position = 0.0

      @worker = Thread.new { run }
      @ticker = Thread.new { tick }
    end

    def configure(target, port)
      post(Command.new(:configure, [], target, port))
    end

    def play(tracks)
      post(Command.new(:play, tracks))
    end

    def enqueue(tracks)
      post(Command.new(:enqueue, tracks))
    end

    def pause_resume
      post(Command.new(:pause))
    end

    def next_track
      post(Command.new(:next))
    end

    def stop
      post(Command.new(:stop))
    end

    def reconnect
      post(Command.new(:reconnect))
    end

    # Stops the renderer if it plays our stream, then the worker and the server.
    def shutdown
      return if @closed
      @closed = true
      @commands << Command.new(:quit)
      @worker.join
    end

    private

    def post(command)
      @commands << command unless @closed
    end

    def say(message)
      @log.call(message)
    end

    def tick
      until @closed
        sleep @poll_interval
        @commands << Command.new(:tick) if @commands.empty?
      end
    end

    def run
      loop do
        command = @commands.pop
        break if command.name == :quit
        begin
          handle(command)
        rescue Error => e
          say(e.message)
        end
      end
      begin
        @avt.stop if @active && @avt # the stream ends with the server
      rescue Error
        nil
      end
      @server.stop
    end

    def handle(command)
      case command.name
      when :tick then poll if @active && @avt
      when :configure then configure_now(command.target, command.port)
      when :play then play_now(command.tracks)
      when :enqueue then enqueue_now(command.tracks)
      when :pause then pause_now
      when :next then next_now
      when :stop then stop_now
      when :reconnect
        disconnect
        connect
      end
    end

    def configure_now(target, port)
      changed = target != @target || port != @port
      @target = target
      @port = port
      disconnect if changed
    end

    def play_now(tracks)
      return if tracks.empty? || !connect
      @server.clear
      @queue = tracks
      start(0)
    end

    def enqueue_now(tracks)
      return if tracks.empty? || !connect
      first_new = @queue.length
      @queue.concat(tracks)
      say("Added #{tracks.length} track(s); the queue has #{@queue.length}.")
      start(first_new) unless @active
    end

    def pause_now
      avt = @avt
      return say("Nothing from foobar2000 is playing on the WiiM.") unless @active && avt
      @paused ? avt.play : avt.pause
      @paused = !@paused
      say(@paused ? "Paused." : "Resumed.")
    end

    def next_now
      return say("Nothing from foobar2000 is playing on the WiiM.") unless @active
      return say("This is the last track in the queue.") if @index + 1 >= @queue.length
      start(@index + 1)
    end

    def stop_now
      @avt&.stop
      @active = false
      @paused = false
    end

    def disconnect
      @server.stop
      @avt = nil
      @renderer = nil
      @active = false
    end

    # Finds the renderer and starts the file server, once. Returns false on failure.
    def connect
      return true if @avt && @server.running?
      renderer = find_renderer
      ip = SSDP.local_ip_for(renderer.host)
      raise Error, "no local network address reaches #{renderer.name}" if ip.nil?
      begin
        @server.start(ip, @port)
      rescue SystemCallError, IOError => e
        raise Error, "cannot start the file server on #{ip}: #{e.message}"
      end
      @renderer = renderer
      @avt = AVTransport.new(renderer.control_url)
      say("Connected to #{renderer.name} (#{renderer.host}); serving files from #{ip}:#{@server.port}.")
      true
    rescue Error => e
      say("Cannot reach the WiiM: #{e.message}")
      false
    end

    def find_renderer
      return UPnP.fetch_renderer(@target) if @target.start_with?("http://")
      say(@target.empty? ? "Looking for a WiiM on the network..." : "Looking for the renderer at #{@target}...")
      found = []
      SSDP.search.each do |location|
        begin
          found << UPnP.fetch_renderer(location)
        rescue Error
          nil
        end
      end
      chosen = Wiimd.choose_renderer(found, @target)
      if chosen
        wiims = found.select(&:wiim?)
        if @target.empty? && wiims.length > 1
          say("Found #{wiims.length} WiiMs (#{wiims.map(&:name).join(", ")}); using #{chosen.name}. " \
              "To pick another, set its IP in Preferences > Advanced > Playback > WiiM.")
        end
        return chosen
      end
      # Linkplay devices serve their description here; tried only when SSDP finds nothing.
      return UPnP.fetch_renderer("http://#{@target}:49152/description.xml") unless @target.empty?
      if found.empty?
        raise Error, "no UPnP renderer answered. Check that the Mac and the WiiM share a network, " \
                     "and that foobar2000 may use the local network."
      end
      raise Error, "found #{found.map(&:name).join(", ")}, but no WiiM. " \
                   "Set its IP in Preferences > Advanced > Playback > WiiM."
    end

    def start(index)
      avt = @avt
      return if avt.nil?
      @index = index
      track = @queue[index]
      @current_url = @server.publish(track.path)
      begin
        avt.set_uri(@current_url, UPnP.didl(@current_url, track.meta))
        avt.play
      rescue Error => e
        @active = false
        return say("Could not start #{describe(track.meta)}: #{e.message}")
      end
      @active = true
      @paused = false
      @seen_playing = false
      @started_at = Time.now.to_f
      @last_poll = @started_at
      @played = 0.0
      @position = 0.0
      say("Playing on #{@renderer&.name} [#{index + 1}/#{@queue.length}]: #{describe(track.meta)}")
    end

    # Follows the renderer: its pause and resume, the end of a track, a Stop pressed on
    # the device, or a switch to another source.
    def poll
      avt = @avt
      return if avt.nil?
      begin
        state = avt.transport_state
      rescue Error => e
        @poll_failures += 1
        if @poll_failures >= 5
          @active = false
          @poll_failures = 0
          say("Lost contact with the WiiM: #{e.message}")
        end
        return
      end
      @poll_failures = 0
      now = Time.now.to_f
      since_last = now - @last_poll
      @last_poll = now

      case state
      when "PLAYING"
        @seen_playing = true
        @paused = false
        @played += since_last
        track_position(avt)
        return
      when "PAUSED_PLAYBACK"
        @seen_playing = true
        @paused = true
        return
      when "TRANSITIONING"
        return
      end

      # STOPPED or NO_MEDIA_PRESENT
      meta = @queue[@index].meta
      if !@seen_playing
        return if now - @started_at < @start_timeout
        say("The WiiM did not start #{describe(meta)}; skipping it.")
      else
        uri = avt.current_uri
        if !uri.empty? && uri != @current_url
          @active = false
          return say("The WiiM switched to another source; foobar2000 stopped sending it tracks.")
        end
        heard = @position > @played ? @position : @played
        if meta.duration > 0 && heard + STOP_MARGIN < meta.duration
          @active = false
          @paused = false
          return say("Stopped on the WiiM.")
        end
      end

      if @index + 1 < @queue.length
        start(@index + 1)
      else
        @active = false
        say("Queue finished.")
      end
    end

    # The last position the renderer reported. It tells a Stop pressed on the WiiM apart
    # from the end of the track, which both leave the renderer STOPPED.
    def track_position(avt)
      position = avt.position
      @position = position if position
    rescue Error
      nil
    end

    def describe(meta)
      meta.artist.empty? ? meta.title : "#{meta.artist} - #{meta.title}"
    end
  end

  # The renderer whose host is host_hint when one is given, otherwise the first WiiM or
  # Linkplay device. Other renderers (TVs, speakers) are never picked without a hint.
  def self.choose_renderer(candidates, host_hint)
    candidates.each do |r|
      return r if host_hint.empty? ? r.wiim? : r.host == host_hint
    end
    nil
  end
end
