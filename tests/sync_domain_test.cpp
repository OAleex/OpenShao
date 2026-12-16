#include "file_ops.h"
#include "sync/domain/base64url.h"
#include "sync/domain/checksum.h"
#include "sync/domain/clock.h"
#include "sync/domain/ids.h"
#include "sync/domain/path.h"
#include "sync/domain/random.h"
#include "sync/domain/types.h"
#include "sync/ports/browser.h"
#include "support/fake_ports.h"
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

}  // namespace

int main() {
    using namespace openshao::sync;
    namespace files = openshao::files;

    // RFC 4648 base64url vectors without padding.
    Check(Base64UrlEncode(std::string_view{}) == "", "empty input encodes to empty text");
    Check(Base64UrlEncode(std::string_view{"f"}) == "Zg", "one byte encodes without padding");
    Check(Base64UrlEncode(std::string_view{"fo"}) == "Zm8", "two bytes encode without padding");
    Check(Base64UrlEncode(std::string_view{"foo"}) == "Zm9v", "three bytes encode to four characters");
    Check(Base64UrlEncode(std::string_view{"foob"}) == "Zm9vYg", "four bytes encode without padding");
    Check(Base64UrlEncode(std::string_view{"fooba"}) == "Zm9vYmE", "five bytes encode without padding");
    Check(Base64UrlEncode(std::string_view{"foobar"}) == "Zm9vYmFy", "six bytes encode without padding");

    // RFC 7636 appendix B.
    Check(CodeChallenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk") ==
              "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM",
          "PKCE S256 challenge matches the RFC 7636 vector");

    std::vector<std::uint8_t> all(256);
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = static_cast<std::uint8_t>(i);
    std::vector<std::uint8_t> decoded;
    Check(Base64UrlDecode(Base64UrlEncode(all), decoded) && decoded == all,
          "base64url round-trips every byte value");
    Check(!Base64UrlDecode("A", decoded), "a length of one modulo four is rejected");
    Check(!Base64UrlDecode("AA=", decoded), "padding is rejected");
    Check(!Base64UrlDecode("A*", decoded), "non-alphabet characters are rejected");
    Check(!Base64UrlDecode("AB", decoded), "non-canonical trailing bits are rejected");
    Check(Base64UrlDecode("AA", decoded) && decoded.size() == 1 && decoded[0] == 0,
          "canonical trailing bits decode");

    Check(Sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "SHA-256 of empty input matches the standard vector");
    Check(Digest("abc") == "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "digest prefixes the lowercase SHA-256 hex");
    Check(Sha256Raw("").size() == 32, "raw SHA-256 is 32 bytes");
    Check(VerifyDigest(std::string_view{"abc"},
                       "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "matching digest verifies");
    Check(!VerifyDigest(std::string_view{"abc"},
                        "sha256:0000000000000000000000000000000000000000000000000000000000000000"),
          "a different digest is rejected");
    Check(VerifyDigest(std::string_view{"abc"},
                       "SHA256:BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"),
          "uppercase hex from another client verifies");

    const auto token = RandomToken(32);
    std::vector<std::uint8_t> token_bytes;
    Check(Base64UrlDecode(token, token_bytes) && token_bytes.size() == 32,
          "random tokens are URL-safe and keep their requested length");
    Check(RandomToken(32) != token, "successive random tokens differ");

    const auto uuid = NewUuidV4();
    Check(uuid.size() == 36 && uuid[8] == '-' && uuid[13] == '-' && uuid[18] == '-' && uuid[23] == '-',
          "UUID has the canonical grouped form");
    Check(uuid[14] == '4', "UUID sets the version 4 nibble");
    Check((uuid[19] == '8' || uuid[19] == '9' || uuid[19] == 'a' || uuid[19] == 'b'),
          "UUID sets the RFC 4122 variant bits");

    Check(Rfc3339(std::chrono::system_clock::from_time_t(0)) == "1970-01-01T00:00:00Z",
          "epoch formats as RFC 3339 UTC");
    Check(NowUtc().size() == 20 && NowUtc().back() == 'Z', "current time has the RFC 3339 shape");
    std::chrono::system_clock::time_point parsed;
    Check(UtcFromRfc3339("1970-01-01T00:00:00Z", parsed) &&
              parsed == std::chrono::system_clock::from_time_t(0),
          "the epoch parses back to the same instant");
    Check(UtcFromRfc3339("2024-02-29T23:59:59Z", parsed) &&
              Rfc3339(parsed) == "2024-02-29T23:59:59Z",
          "a leap day round-trips through RFC 3339");
    Check(!UtcFromRfc3339("2026-02-29T00:00:00Z", parsed), "an invalid calendar day is rejected");
    Check(!UtcFromRfc3339("2026-01-01T24:00:00Z", parsed), "an out-of-range hour is rejected");
    Check(!UtcFromRfc3339("2026-01-01T00:00:00+00:00", parsed), "a numeric offset is rejected");
    Check(!UtcFromRfc3339("2026-01-01T00:00:00", parsed), "a missing Z is rejected");
    Check(!UtcFromRfc3339("", parsed), "empty time text is rejected");

    const auto device = NewDeviceId();
    Check(IsDeviceId(device), "a generated device ID is canonical");
    Check(device != NewDeviceId(), "successive device IDs differ");
    Check(!IsDeviceId("00000000-0000-1000-8000-000000000000"), "a non-v4 UUID is not a device ID");
    Check(!IsDeviceId("ABC00000-0000-4000-8000-000000000000"), "uppercase is not canonical");
    const auto snapshot = NewSnapshotId();
    Check(IsSnapshotId(snapshot), "a generated snapshot ID is canonical");
    Check(snapshot != NewSnapshotId(), "successive snapshot IDs differ");
    Check(!IsSnapshotId(device), "a device ID is not a snapshot ID");

    Check(ToString(SyncStatus::Conflict) == std::string("conflict"), "status names are stable");
    Check(ToString(SyncErrorCode::CorruptRemote) == std::string("corrupt_remote"), "error names are stable");
    Check(!SyncError{}, "an empty error is false");
    Check(static_cast<bool>(SyncError{SyncErrorCode::Offline, "offline"}), "a set error is true");
    Check(SnapshotManifest{}.schemaVersion == kSchemaVersion && SnapshotManifest{}.logicalId == kLogicalId,
          "manifest defaults match the schema");

    Check(files::SafeRelative("E/UDATA/4d570029/slot/save.dat"), "console save paths are safe");
    Check(files::SafeRelative("openshao-save-page-01.bin"), "sidecar names are safe");
    Check(!files::SafeRelative("../escape"), "parent traversal is rejected");
    Check(!files::SafeRelative("/absolute"), "absolute paths are rejected");
    Check(!files::SafeRelative("a\\b"), "backslashes are rejected");
    Check(!files::SafeRelative("a//b"), "empty components are rejected");
    Check(!files::SafeRelative("a/./b"), "dot components are rejected");
    Check(!files::SafeRelative("CON"), "reserved device names are rejected");
    Check(!files::SafeRelative("a:b"), "drive separators are rejected");
    Check(!files::SafeRelative("a/"), "trailing separators are rejected");

    Check(BundleEntry("E/UDATA/4d570029/slot/save.dat") == "files/E/UDATA/4d570029/slot/save.dat",
          "a save path maps under files/");
    Check(BundleEntry("../escape").empty(), "an unsafe save path has no bundle entry");
    std::string save;
    Check(SavePath("files/E/UDATA/4d570029/slot/save.dat", save) &&
              save == "E/UDATA/4d570029/slot/save.dat",
          "a bundle entry maps back to its save path");
    Check(!SavePath("manifest.json", save), "the manifest is not a save entry");
    Check(!SavePath("other/save.dat", save), "an unknown prefix is rejected");
    Check(!SavePath("files/", save), "an empty save entry is rejected");
    Check(!SavePath("files/../escape", save), "traversal in an entry is rejected");
    Check(!SavePath("files//save.dat", save), "empty entry components are rejected");

    Check(ValidateSavePaths({"a/save.dat", "b/save.dat"}).issue == PathIssue::None,
          "distinct save paths validate");
    const auto duplicate = ValidateSavePaths({"a/save.dat", "a/save.dat"});
    Check(duplicate.issue == PathIssue::Duplicate && duplicate.second == "a/save.dat",
          "an exact duplicate is reported");
    const auto folded = ValidateSavePaths({"a/Save.dat", "a/save.dat"});
    Check(folded.issue == PathIssue::CaseDuplicate && folded.first == "a/Save.dat",
          "a case-folded duplicate is reported");
    Check(ValidateSavePaths({"../escape"}).issue == PathIssue::Unsafe,
          "an unsafe save path is reported");
    const auto entries = SortedBundleEntries({"b/save.dat", "a/save.dat"});
    Check(entries.size() == 3 && entries[0] == "files/a/save.dat" &&
              entries[1] == "files/b/save.dat" && entries[2] == "manifest.json",
          "bundle entries sort deterministically with the manifest last");

    testing::FakeClock fakeClock;
    Check(fakeClock.Now() == std::chrono::system_clock::from_time_t(0),
          "the fake clock starts at the epoch");
    fakeClock.Advance(std::chrono::seconds{90});
    Check(Rfc3339(fakeClock.Now()) == "1970-01-01T00:01:30Z", "the fake clock advances deterministically");

    std::vector<std::uint8_t> seed(16);
    for (std::size_t i = 0; i < seed.size(); ++i) seed[i] = static_cast<std::uint8_t>(i);
    testing::FakeRandomSource fakeRandom(seed);
    Check(NewUuidV4(fakeRandom) == "00010203-0405-4607-8809-0a0b0c0d0e0f",
          "a UUID from fixed bytes is deterministic");
    const auto fakeSnapshot = NewSnapshotId(fakeRandom);
    Check(fakeSnapshot == Base64UrlEncode(seed) && IsSnapshotId(fakeSnapshot),
          "a snapshot ID from fixed bytes is deterministic");

    testing::FakeHttpTransport http;
    HttpResponse response;
    response.status = 200;
    response.body = "{}";
    http.Enqueue(response);
    HttpRequest request;
    request.method = "POST";
    request.url = "https://example.invalid/drive";
    request.headers.push_back({"Authorization", "Bearer token"});
    const auto returned = http.Send(request);
    Check(returned.status == 200 && returned.body == "{}" && http.requests.size() == 1 &&
              http.requests[0].method == "POST" && http.requests[0].headers.size() == 1,
          "the fake transport records the request and returns the queued response");

    testing::FakeVault vault;
    std::string storedToken;
    std::string error;
    Check(!vault.Load(storedToken, error) && !error.empty(), "an empty fake vault reports no credential");
    Check(vault.Save("refresh-token", error) && vault.stored(), "the fake vault stores a token");
    Check(vault.Load(storedToken, error) && storedToken == "refresh-token", "the fake vault returns the token");
    Check(vault.Erase(error) && !vault.stored(), "the fake vault erases the token");

    testing::FakeSaveStore store;
    const std::vector<std::uint8_t> bytes{1, 2, 3};
    std::vector<std::string> listed;
    Check(store.Write("E/x.bin", bytes, error), "the fake store writes a save");
    Check(store.Write("E/a.bin", bytes, error), "the fake store writes a second save");
    Check(store.List(listed, error) && listed.size() == 2 && listed[0] == "E/a.bin" &&
              listed[1] == "E/x.bin",
          "the fake store lists saves in path order");
    std::vector<std::uint8_t> read;
    Check(store.Read("E/x.bin", read, error) && read == bytes, "the fake store reads the written bytes");
    Check(!store.Read("E/missing.bin", read, error), "the fake store reports a missing save");

    Check(ValidBrowserUrl("https://accounts.google.com/o/oauth2/v2/auth?client_id=x"),
          "a consent HTTPS URL is accepted");
    Check(!ValidBrowserUrl("http://accounts.google.com/"), "a plain HTTP consent URL is refused");
    Check(!ValidBrowserUrl("https://accounts.google.com/\r\nInjected: yes"),
          "a consent URL with a line break is refused");

    if (failures)
        std::cerr << failures << " sync domain check(s) failed\n";
    else
        std::cout << "PASS: verified base64url, PKCE, SHA-256, CSPRNG, IDs, clock, types and path safety\n";
    return failures ? 1 : 0;
}
