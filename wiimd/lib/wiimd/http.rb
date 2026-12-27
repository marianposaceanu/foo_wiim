# Small HTTP helpers: byte ranges, content types and URL resolution.

module Wiimd
  # The answer to a Range header: serve everything, a part, or nothing.
  class ByteRange
    attr_reader :status, :first, :last

    def initialize(status, first = 0, last = 0)
      @status = status # :all, :part or :unsatisfiable
      @first = first
      @last = last
    end

    def length
      @last - @first + 1
    end

    def part?
      @status == :part
    end

    def unsatisfiable?
      @status == :unsatisfiable
    end
  end

  module HTTP
    MIME_TYPES = {
      "flac" => "audio/flac", "mp3" => "audio/mpeg", "m4a" => "audio/mp4", "mp4" => "audio/mp4",
      "aac" => "audio/aac", "wav" => "audio/wav", "aif" => "audio/aiff", "aiff" => "audio/aiff",
      "ogg" => "audio/ogg", "oga" => "audio/ogg", "opus" => "audio/ogg", "wma" => "audio/x-ms-wma",
      "ape" => "audio/x-ape", "wv" => "audio/x-wavpack", "dsf" => "audio/x-dsf", "dff" => "audio/x-dff",
      "jpg" => "image/jpeg", "jpeg" => "image/jpeg", "png" => "image/png"
    }

    # Lower-case extension of a file name without the dot, or "" when it has none.
    def self.extension(path)
      name = File.basename(path)
      dot = name.rindex(".")
      return "" if dot.nil? || dot == 0
      ext = name[(dot + 1)..].downcase
      return "" if ext.empty? || ext.length > 8
      ext.each_char { |c| return "" unless digit?(c) || (c >= "a" && c <= "z") }
      ext
    end

    def self.mime_type(path)
      MIME_TYPES.fetch(extension(path), "application/octet-stream")
    end

    # Reads one "bytes=a-b", "bytes=a-" or "bytes=-n" range for a file of `size` bytes.
    # Several ranges, other units or a malformed header mean the whole file.
    def self.parse_range(header, size)
      all = ByteRange.new(:all, 0, size - 1)
      return all if header.nil?
      spec = header.strip.downcase
      return all unless spec.start_with?("bytes=")
      spec = spec[6..].strip
      return all if spec.include?(",")
      dash = spec.index("-")
      return all if dash.nil?
      from = spec[0, dash].strip
      to = spec[(dash + 1)..].strip

      if from.empty? # the last n bytes
        return all unless number?(to)
        n = to.to_i
        return ByteRange.new(:unsatisfiable) if n == 0 || size == 0
        return ByteRange.new(:part, n >= size ? 0 : size - n, size - 1)
      end

      return all unless number?(from)
      first = from.to_i
      last = size - 1
      unless to.empty?
        return all unless number?(to) && to.to_i >= first
        last = to.to_i
      end
      return ByteRange.new(:unsatisfiable) if first >= size
      ByteRange.new(:part, first, last < size ? last : size - 1)
    end

    # Resolves ref against base the way a UPnP description's URLs need: absolute,
    # host-relative ("/ctl") or relative to the description's directory ("ctl").
    def self.resolve(base, ref)
      return ref if ref.start_with?("http://") || ref.start_with?("https://")
      origin_end = base.index("/", base.index("//").to_i + 2) || base.length
      origin = base[0, origin_end]
      return origin + ref if ref.start_with?("/")
      path = base[origin_end..] || "/"
      path = "/" if path.empty?
      origin + path[0, path.rindex("/").to_i + 1] + ref
    end

    def self.number?(s)
      return false if s.empty? || s.length > 18
      s.each_char { |c| return false unless digit?(c) }
      true
    end

    def self.digit?(c)
      c >= "0" && c <= "9"
    end
  end
end
