#!/usr/bin/env python3
#
# tools/tts/patch.py <dir> — the copies of MeCab and hts_engine that
# tools/tts/build.sh compiles, changed to read their files from what
# tts_file (lib/libtts/tts.c) gives (design 6.5.9)
#
#   <dir>/mecab  a copy of open_jtalk-1.11/mecab/src
#   <dir>/hts    a copy of hts_engine_API-1.10/lib
#
import sys

p = sys.argv[1]

# mecab's Mmap (its POSIX half, the last): a file of the dictionary is the
# bytes tts_file holds for its name, never freed
m = open(p + '/mecab/mmap.h', encoding='latin-1').read()
m = m.replace('#include "config.h"',
              '#include "config.h"\n'
              'extern "C" int tts_file(const char *name, const void **data, unsigned long *len);', 1)
a = m.rindex('  bool open(const char *filename, const char *mode = "r") {')
b = m.index('    return true;', a)
body = '''  bool open(const char *filename, const char *mode = "r") {
    this->close();
    const void *d = 0;
    unsigned long n = 0;
    if (!tts_file(filename, &d, &n)) {
      what_.stream_ << "no such dictionary file: " << filename;
      return false;
    }
    text = reinterpret_cast<T *>(const_cast<void *>(d));
    length = n;
    fileName = std::string(filename);
    flag = O_RDONLY;
    fd = -1;
'''
m = m[:a] + body + m[b:]
c = m.index('  void close() {', a)
e = m.index('  Mmap(): text(0), fd(-1) {}', c)
m = m[:c] + '  void close() {\n    text = 0;\n    fd = -1;\n  }\n\n' + m[e:]
open(p + '/mecab/mmap.h', 'w', encoding='latin-1').write(m)

# The settings file is not read (Open JTalk sets the values in its code):
# its file stream, opened for nothing, is not made either. The toolchain's
# C++ library is built without threads and its file streams do not agree
# in size with what the headers of include/tscxx, which have them, lay out.
q = open(p + '/mecab/param.cpp', encoding='latin-1').read()
q = q.replace('  std::ifstream ifs(WPATH(filename));\n', '', 1)
open(p + '/mecab/param.cpp', 'w', encoding='latin-1').write(q)

# hts_engine: a voice named "mem:<name>" is the bytes tts_file holds; the
# position of a file is asked of newlib's ftell, its fpos_t having no __pos
h = open(p + '/hts/HTS_misc.c', encoding='latin-1').read()
h = h.replace('HTS_File *HTS_fopen_from_fn(const char *name, const char *opt)\n{\n'
              '   HTS_File *fp = (HTS_File *) HTS_calloc(1, sizeof(HTS_File));\n',
              'extern int tts_file(const char *name, const void **data, unsigned long *len);\n'
              'HTS_File *HTS_fopen_from_fn(const char *name, const char *opt)\n{\n'
              '   const void *d;\n'
              '   unsigned long n;\n'
              '   if (strncmp(name, "mem:", 4) == 0 && tts_file(name + 4, &d, &n))\n'
              '      return HTS_fopen_from_data((void *) d, (size_t) n);\n'
              '   HTS_File *fp = (HTS_File *) HTS_calloc(1, sizeof(HTS_File));\n', 1)
h = h.replace('return (size_t) pos.__pos;', 'return (size_t) ftell((FILE *) fp->pointer);', 1)
open(p + '/hts/HTS_misc.c', 'w', encoding='latin-1').write(h)
