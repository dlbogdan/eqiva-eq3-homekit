// HapOut byte-equivalence: upstream's buffer vs this fork's (host build, no ESP-IDF).
//
// OldBuf is HomeSpan upstream's HapStreamBuffer: derives from std::streambuf,
// setp/pptr/pbump/overflow/sync, with the Serial/crypto parts replaced by a
// record of what each flush hands to the SHA-384 hash and to ChaChaPoly.
// NewBuf is this fork's version: same fields, same filling order, no base class.
// If the two record the same chunks for the same input, the encrypted HAP byte
// stream is unchanged by the cut that removed std::ostream/std::streambuf from
// HomeSpan's output object (docs/eqiva/BENCH.md, "Sizes").
//
// Both bodies are transcribed here rather than compiled from the tree: the real
// one needs Arduino and mbedTLS. That is the limit of what this proves - it pins
// the semantics of the two designs, it does not tie them to the source files.
// The same filling rules live in components/HomeSpan/upstream/src/HAP.{h,cpp}.
//
//   cmake -S test/host -B build-host && cmake --build build-host && ctest --test-dir build-host
// or:   clang++ -std=c++17 -O1 -o /tmp/hapbuf_equiv test/host/src/hapbuf_equiv.cpp && /tmp/hapbuf_equiv

#include <cstdio>
#include <cstring>
#include <string>
#include <sstream>
#include <vector>

struct OldBuf : public std::streambuf {
  const size_t bufSize = 1024;
  char *buffer;
  size_t byteCount = 0;
  std::vector<std::string> chunks;
  size_t getSize(){ return (byteCount + pptr() - pbase()); }

  OldBuf(){ buffer = new char[bufSize + 1]; setp(buffer, buffer + bufSize - 1); }
  ~OldBuf(){ sync(); delete[] buffer; }

  void flushBuffer(){
    int num = pptr() - pbase();
    byteCount += num;
    buffer[num] = '\0';
    chunks.push_back(std::string(buffer, num));
    pbump(-num);
  }
  int_type overflow(int_type c) override {
    if(c != EOF){ *pptr() = c; pbump(1); }
    flushBuffer();
    return c;
  }
  int sync() override { flushBuffer(); byteCount = 0; return 0; }
};

struct NewBuf {
  const size_t bufSize = 1024;
  char *buffer;
  size_t byteCount = 0;
  std::vector<std::string> chunks;
  char *putBase, *putPtr, *putLast;
  size_t getSize(){ return (byteCount + putPtr - putBase); }

  NewBuf(){
    buffer = new char[bufSize + 1];
    putBase = buffer; putPtr = buffer; putLast = buffer + bufSize - 1;
  }
  ~NewBuf(){ sync(); delete[] buffer; }

  void flushBuffer(){
    int num = putPtr - putBase;
    byteCount += num;
    buffer[num] = '\0';
    chunks.push_back(std::string(buffer, num));
    putPtr = putBase;
  }
  void overflow(int c){ *putPtr++ = c; flushBuffer(); }
  void sync(){ flushBuffer(); byteCount = 0; }

  size_t write(const char *s, size_t n){
    size_t written = 0;
    while(written < n){
      size_t avail = (size_t)(putLast - putPtr);
      if(avail){
        size_t chunk = avail < (n - written) ? avail : (n - written);
        memcpy(putPtr, s, chunk);
        putPtr += chunk; s += chunk; written += chunk;
        continue;
      }
      overflow(*s);
      s++; written++;
    }
    return written;
  }
  void put(char c){ if(putPtr < putLast) *putPtr++ = c; else overflow(c); }
};

static std::string payload(size_t n){
  std::string s(n, '\0');
  for(size_t i = 0; i < n; i++)
    s[i] = (char)('A' + (i % 26));
  return s;
}

int main(){
  int fails = 0;

  struct Step { int kind; size_t n; };            // kind 0 = write, 1 = put, 2 = sync
  std::vector<Step> script;
  for(size_t n : {(size_t)0, (size_t)1, (size_t)5, (size_t)1022, (size_t)1023, (size_t)1024,
                  (size_t)1025, (size_t)2047, (size_t)2048, (size_t)4096, (size_t)9999}){
    script.push_back({0, n});
    script.push_back({2, 0});
  }
  // interleavings around the 1023/1024 boundary
  for(size_t a : {(size_t)1, (size_t)500, (size_t)1022, (size_t)1023, (size_t)1024}){
    for(size_t b : {(size_t)0, (size_t)1, (size_t)2, (size_t)500, (size_t)1024}){
      script.push_back({0, a});
      script.push_back({1, 0});
      script.push_back({0, b});
      script.push_back({2, 0});
    }
  }

  OldBuf oldb;
  NewBuf newb;
  std::ostream oldos(&oldb);                      // upstream used std::ostream as the driver

  for(auto &st : script){
    if(st.kind == 0){
      std::string p = payload(st.n);
      oldos.write(p.data(), (std::streamsize)p.size());
      newb.write(p.data(), p.size());
    } else if(st.kind == 1){
      oldos.put('Z');
      newb.put('Z');
    } else {
      oldos.flush();
      newb.sync();
    }
    if(oldb.chunks.size() != newb.chunks.size()){
      printf("chunk COUNT differs after a step: old=%zu new=%zu\n", oldb.chunks.size(), newb.chunks.size());
      fails++;
      break;
    }
  }
  oldos.flush();
  newb.sync();

  if(oldb.chunks.size() != newb.chunks.size()){
    printf("final chunk count differs: old=%zu new=%zu\n", oldb.chunks.size(), newb.chunks.size());
    fails++;
  } else {
    for(size_t i = 0; i < oldb.chunks.size(); i++)
      if(oldb.chunks[i] != newb.chunks[i]){
        printf("chunk %zu differs: old=%zu bytes new=%zu bytes\n", i, oldb.chunks[i].size(), newb.chunks[i].size());
        fails++;
        break;
      }
  }
  printf("fill/order: %zu chunks compared, %s\n", oldb.chunks.size(), fails ? "DIFFERS" : "identical");

  // integer formatting: our digits vs std::ostream's
  int intFails = 0;
  long samples[] = {0, 1, 7, 42, 999, -1, -42, -999, 2147483647L, -2147483648L,
                    4294967295UL, 1000000000L, -1000000000L, 65535, -32768};
  for(long v : samples){
    std::ostringstream oss;
    oss << v;
    char ours[32];
    {
      unsigned long mag = v < 0 ? (0UL - (unsigned long)v) : (unsigned long)v;
      char d[24]; int n = 0;
      do { d[n++] = (char)('0' + (mag % 10)); mag /= 10; } while(mag);
      int o = 0;
      if(v < 0) ours[o++] = '-';
      while(n) ours[o++] = d[--n];
      ours[o] = '\0';
    }
    if(oss.str() != std::string(ours)){
      printf("integer differs: ostream=\"%s\" ours=\"%s\"\n", oss.str().c_str(), ours);
      intFails++;
    }
  }
  printf("integer formatting: %ld samples, %s\n", (long)(sizeof(samples)/sizeof(samples[0])),
         intFails ? "DIFFERS" : "identical");

  return (fails || intFails) ? 1 : 0;
}
