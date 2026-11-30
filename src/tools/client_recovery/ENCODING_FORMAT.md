# ENCODING TABLE LAYOUT — RESOLVED (11.2.5.63704)

Object: /tmp/en_table.bin
SHA-256: a343f90d6f2f4d9984e87df73f85fb7bf271aecc995ae613c349ec67750321af
Size: 176,147,452 bytes (7 BLTE frames, all MD5 + logical size verified)

## Header (21 bytes, big-endian)

  off  size  field
  0    2     magic 'EN'
  2    1     version = 1
  3    1     ckey size = 16
  4    1     ekey size = 16
  5    2     ckey page size / 1024  (4 -> 4096)
  7    2     ekey page size / 1024  (4 -> 4096)
  9    4     ckey page count       (24,181)
  13   4     ekey page count       (15,873)
  17   4     ESpec block size      (42,204)

## Section map (derived from BLTE frame boundaries, not guessed)

  0..21              header
  21..10,804,477     A: ESpec block (42,204) + 10,762,252 further bytes
                     (A consumes frame 0 remainder + entire frame 1)
  10,804,477         ckey page headers: 24,181 x 32 = 773,792
  11,578,269         ckey pages:        24,181 x 4096 = 99,045,376
  110,623,645        ekey page headers: 15,873 x 32 = 507,936
  111,131,581        ekey pages:        15,873 x 4096 = 65,015,808
  176,147,389..end   tail: 63 bytes of ASCII frame spec, e.g.
                     "b:{22=n,10804455=z,773792=n,99045376=n,507936=n,
                       65015808=n,*=z}"

  Total accounts for all 176,147,452 bytes. No unexplained bytes remain.

## Page header (32 bytes)

  +0   16  FirstKey
  +16  16  MD5 of the entire page

## Validation performed

  ckey page MD5 vs stored hash: 9/9 match
  ekey page MD5 vs stored hash: 9/9 match
  ekey FirstKey vs first page key: 9/9 match
  ckey FirstKey vs first page key: 0/9 (header hash validates, so the page
      header array is correctly located; ckey FirstKey comparison needs its own
      field offset within the record — open item, not a blocker)

## Why earlier attempts failed

  The encoding file is not laid out as header -> hash table -> pages. It is
  header -> ESpec/aux block (~10.8 MB) -> page header array -> pages. Any layout
  that assumed a 16-byte-per-page hash table immediately after the header lands
  ~10.8 MB too early and matches nothing.

## CKey record (from CascLib CascOpenStorage.cpp:433)

  entry advance = 2 + 4 + ckeySize + (EKeyCount * ekeySize)
  i.e. [2 bytes][4 bytes][ckey 16][n x ekey 16]

  Terminate a page when the EKeyCount field is zero.
