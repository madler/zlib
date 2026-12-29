/*
 * Test program for gzifstream and gzofstream
 *
 * by Ludwig Schwardt <schwardt@sun.ac.za>
 * original version by Kevin Ruland <kevin@rodin.wustl.edu>
 */

#include "zfstream.h"
#include <cstring>       // for strlen, memcmp
#include <fcntl.h>       // for open flags
#include <sys/stat.h>    // for stat
#ifdef _WIN32
#  include <io.h>        // for _open, _close, _unlink, _get_osfhandle
#  define TEST_OPEN _open
#  define TEST_CLOSE _close
#  define TEST_UNLINK _unlink
#  define TEST_OPEN_FLAGS (_O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY)
#  define TEST_OPEN_MODE (_S_IREAD | _S_IWRITE)
#else
#  include <unistd.h>     // for close, unlink
#  define TEST_OPEN open
#  define TEST_CLOSE close
#  define TEST_UNLINK unlink
#  define TEST_OPEN_FLAGS (O_WRONLY | O_CREAT | O_TRUNC)
#  define TEST_OPEN_MODE 0644
#endif
#include <iostream>      // for cout

static bool
fd_is_open(int fd)
{
#ifdef _WIN32
  return _get_osfhandle(fd) != -1;
#else
  return fcntl(fd, F_GETFD) != -1;
#endif
}

int main() {

  gzofstream outf;
  gzifstream inf;
  char buf[80];

  outf.open("test1.txt.gz");
  outf << "The quick brown fox sidestepped the lazy canine\n"
       << 1.3 << "\nPlan " << 9 << std::endl;
  outf.close();
  std::cout << "Wrote the following message to 'test1.txt.gz' (check with zcat or zless):\n"
            << "The quick brown fox sidestepped the lazy canine\n"
            << 1.3 << "\nPlan " << 9 << std::endl;

  std::cout << "\nReading 'test1.txt.gz' (buffered) produces:\n";
  inf.open("test1.txt.gz");
  while (inf.getline(buf,80,'\n')) {
    std::cout << buf << "\t(" << inf.rdbuf()->in_avail() << " chars left in buffer)\n";
  }
  inf.close();

  outf.rdbuf()->pubsetbuf(0,0);
  outf.open("test2.txt.gz");
  outf << setcompression(Z_NO_COMPRESSION)
       << "The quick brown fox sidestepped the lazy canine\n"
       << 1.3 << "\nPlan " << 9 << std::endl;
  outf.close();
  std::cout << "\nWrote the same message to 'test2.txt.gz' in uncompressed form";

  std::cout << "\nReading 'test2.txt.gz' (unbuffered) produces:\n";
  inf.rdbuf()->pubsetbuf(0,0);
  inf.open("test2.txt.gz");
  while (inf.getline(buf,80,'\n')) {
    std::cout << buf << "\t(" << inf.rdbuf()->in_avail() << " chars left in buffer)\n";
  }
  inf.close();

  // Attaching to a file descriptor must finish the gzip stream when the
  // stream is destroyed, without closing the caller's descriptor.
  const char *path = "test3.txt.gz";
  const char *text = "attached stream\n";
  int fd = TEST_OPEN(path, TEST_OPEN_FLAGS, TEST_OPEN_MODE);
  if (fd == -1) {
    std::cerr << "could not open " << path << std::endl;
    return 1;
  }
  {
    gzofstream gzout(fd, std::ios::out);
    gzout << text;
  }
  if (!fd_is_open(fd)) {
    std::cerr << "attached gzofstream closed the caller's descriptor" << std::endl;
    return 1;
  }
  TEST_CLOSE(fd);

  // Read the file back through zlib so a missing gzip trailer (or a bad
  // CRC or length) shows up here.
  gzFile in = gzopen(path, "rb");
  if (in == NULL) {
    std::cerr << "could not reopen " << path << std::endl;
    return 1;
  }
  char readback[64];
  int got = gzread(in, readback, sizeof(readback) - 1);
  int closed = gzclose(in);
  if (got != (int)strlen(text) || memcmp(readback, text, got) != 0) {
    std::cerr << "attached gzofstream did not write the expected text" << std::endl;
    return 1;
  }
  if (closed != Z_OK) {
    std::cerr << "attached gzofstream left an incomplete gzip stream" << std::endl;
    return 1;
  }
  TEST_UNLINK(path);

  return 0;

}
