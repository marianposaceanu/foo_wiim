# Copies file bytes to a socket in C, for the Spinel build only.
#
# Spinel strings end at the first NUL byte, and audio files are full of them, so the
# bytes must not pass through a Ruby String. This copies one chunk per call; the Ruby
# side waits for the socket between calls, so a paused renderer never blocks a worker.
# Under CRuby the file server uses IO.copy_stream instead.

module Wiimd
  module Native
    ffi_source <<~C
      #include <errno.h>
      #include <fcntl.h>
      #include <unistd.h>

      /* Sends up to max bytes of file from offset. Returns the bytes sent, 0 when the
         socket is full (wait until it is writable), or -1 on an error or end of file. */
      long wiimd_copy_chunk(long sock, long file, long offset, long max) {
        char buf[65536];
        if (max > (long)sizeof buf) max = (long)sizeof buf;
        int flags = fcntl((int)sock, F_GETFL, 0);
        if (flags >= 0 && !(flags & O_NONBLOCK)) fcntl((int)sock, F_SETFL, flags | O_NONBLOCK);
        ssize_t n = pread((int)file, buf, (size_t)max, (off_t)offset);
        if (n <= 0) return -1;
        ssize_t done = 0;
        while (done < n) {
          ssize_t w = write((int)sock, buf + done, (size_t)(n - done));
          if (w < 0 && errno == EINTR) continue;
          if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
          if (w <= 0) return -1;
          done += w;
        }
        return (long)done;
      }
    C

    ffi_func :wiimd_copy_chunk, [:long, :long, :long, :long], :long
  end
end
