# XeKeysConsolePrivateKeySign / XeKeysConsoleSignatureVerification: a pair that agrees

Tests: `sys_adapter_tests` (ConsoleSignatures). No game has run with this change, and it changes what titles do at their
start: it is a commit of its own, to land or be held alone.

## The fault

Signing wrote nothing and checking always answered 0. XAPI's cache partition code (Forza 2 82755630) reads a 0x400-byte
header from the partition, checks its magic and its signature, and formats the partition when either is wrong. With 0
every start formatted it.

## Read in the titles

- The hash is XeCryptSha of 88 bytes at +0x22C of the header; the signature, 0x228 bytes, is at +4. What signing returns
  is not used.
- Checking passes when r3 is not 0 and the word at r5 (cleared before the call) is not 0 either.

| Title | Signs at | Checks at |
|---|---|---|
| Burnout Paradise | 825AA3BC | 825AA2DC |
| Burnout Paradise, update module | 88678EA4 | 88678DC4 |
| Call of Duty: Black Ops | 824E4AEC | 824E4A0C |
| Crackdown | 82745084 | 82744FA4 |
| Far Cry 3 | 836299D4 | 836298F4 |
| Forza Motorsport 2 | 8275525C | 8275517C |
| Grand Theft Auto IV | 829A2A54 | 829A2974 |
| Mirror's Edge | 829FB94C | 829FB86C |
| SmackDown vs. Raw 2009 | 825A1E3C | 825A1D5C |

## The change

The console signs with a private key Any360 does not have. A digest (HMAC-SHA-1) keyed by the machine's id
(`TitleSettings::machine_id`) fills the signature's 0x80 bytes, after a certificate holding its size and the console id.
The digest covers the hash and the certificate.

**Inferred, not read**: the word at r5 means "signed by this console"; the certificate's first fields.

## The transition

- A header an earlier Any360 left was never signed: refused, so the title formats once more, then signs.
- A signature cut short or half written, at any of its 0x228 lengths, is refused, as is any changed byte.
- The next run accepts what this one signed: the test holds the bytes worked out apart from this code, and the machine's
  id is constant.

## To check in games

Two starts in a row of a title above: the first formats its cache partition, the second keeps it. What a title does with
a cache it finds valid has never been seen under Any360.
