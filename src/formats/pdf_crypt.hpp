#pragma once

#include "formats/pdf_syntax.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// PDF standard security handler (ISO 32000-1/-2 clause 7.6): RC4 and AES
// decryption with the revision 2-6 key derivations. Qt-free, so the
// hashes and ciphers are implemented here; they are small, fully specified, and a
// dependency would cost more than the ~400 lines they take.
//
// Encryption is written in one form only: AES-256, revision 6 (PDF 2.0), for an open
// password (make_aes256_security, and formats/pdf_finish.hpp, which encrypts a finished
// file). Patchy never writes RC4 or the older AES-128 handler.

namespace patchy::pdf {

// Digest primitives, exposed for tests.
[[nodiscard]] std::array<std::uint8_t, 16> md5(std::span<const std::uint8_t> data);
[[nodiscard]] std::array<std::uint8_t, 32> sha256(std::span<const std::uint8_t> data);
[[nodiscard]] std::array<std::uint8_t, 48> sha384(std::span<const std::uint8_t> data);
[[nodiscard]] std::array<std::uint8_t, 64> sha512(std::span<const std::uint8_t> data);

// RC4 with an arbitrary-length key; output size equals input size.
[[nodiscard]] std::vector<std::uint8_t> rc4(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data);

// AES-CBC decryption for 128/192/256-bit keys. `data` starts with the 16-byte IV
// unless `iv_in_data` is false (revision 6 uses a zero IV for the key unwrap).
// Strips PKCS#7 padding when `strip_padding`. Returns empty on malformed input.
[[nodiscard]] std::vector<std::uint8_t> aes_cbc_decrypt(std::span<const std::uint8_t> key,
                                                        std::span<const std::uint8_t> data, bool iv_in_data = true,
                                                        bool strip_padding = true);

// AES-CBC encryption with PKCS#7 padding for 128/192/256-bit keys: the 16-byte `iv`
// followed by the ciphertext, the form a PDF stream or string holds (clause 7.6.3).
// Empty when the key or IV has the wrong size.
[[nodiscard]] std::vector<std::uint8_t> aes_cbc_encrypt(std::span<const std::uint8_t> key,
                                                        std::span<const std::uint8_t> iv,
                                                        std::span<const std::uint8_t> data);

// The standard security handler's entries for a new AES-256 (revision 6) file:
// algorithms 8, 9 and 10 of ISO 32000-2 clause 7.6.4.4.
struct Aes256Security {
  std::vector<std::uint8_t> file_key;  // 32 bytes: every string and stream is encrypted with it
  std::string owner_hash;              // /O, 48 bytes
  std::string user_hash;               // /U, 48 bytes
  std::string owner_key;               // /OE, 32 bytes
  std::string user_key;                // /UE, 32 bytes
  std::string perms;                   // /Perms, 16 bytes
  std::int32_t permissions{-4};        // /P
};
// Random bytes make_aes256_security consumes: the file key, four 8-byte salts, and the four
// random bytes of /Perms.
inline constexpr std::size_t kAes256SecurityRandomBytes = 32 + 4 * 8 + 4;
// Passwords are UTF-8 (the caller normalizes them; revision 6 asks for SASLprep, which is the
// identity for the ASCII most passwords are) and are cut to 127 bytes, as the reader cuts
// them. `random` must hold kAes256SecurityRandomBytes bytes from a secure source. Nullopt
// when it does not.
[[nodiscard]] std::optional<Aes256Security> make_aes256_security(std::string_view user_password,
                                                                 std::string_view owner_password,
                                                                 std::span<const std::uint8_t> random,
                                                                 std::int32_t permissions = -4);

// The decryption state for one open file.
class Decryptor {
public:
  struct Inputs {
    int v{0};
    int revision{0};
    int length_bits{40};
    std::string owner_hash;      // /O
    std::string user_hash;       // /U
    std::string owner_key;       // /OE (revisions 5 and 6)
    std::string user_key;        // /UE (revisions 5 and 6)
    std::int64_t permissions{0};  // /P, sign-extended
    bool encrypt_metadata{true};
    std::string first_file_id;   // the first element of the trailer /ID
    // The stream/string crypt filter methods from /CF + /StmF + /StrF:
    // "Identity", "V2" (RC4), "AESV2", "AESV3".
    std::string stream_method{"V2"};
    std::string string_method{"V2"};
  };

  // Derives the file key from the password (tried as the user password, then as
  // the owner password). Returns nullopt when the password is wrong or the
  // handler revision is unsupported.
  [[nodiscard]] static std::optional<Decryptor> create(const Inputs& inputs, std::string_view password);

  // Decrypts one stream's or string's bytes with the object's own key.
  [[nodiscard]] std::vector<std::uint8_t> decrypt_stream(std::uint32_t object_number, std::uint16_t generation,
                                                         std::span<const std::uint8_t> data) const;
  [[nodiscard]] std::string decrypt_string(std::uint32_t object_number, std::uint16_t generation,
                                           std::string_view data) const;

  [[nodiscard]] bool strings_are_identity() const noexcept { return string_method_ == Method::Identity; }

private:
  enum class Method { Identity, Rc4, Aes };

  [[nodiscard]] std::vector<std::uint8_t> object_key(std::uint32_t object_number, std::uint16_t generation,
                                                     Method method) const;
  [[nodiscard]] std::vector<std::uint8_t> apply(Method method, std::span<const std::uint8_t> key,
                                                std::span<const std::uint8_t> data) const;

  std::vector<std::uint8_t> file_key_;
  int revision_{0};
  Method stream_method_{Method::Rc4};
  Method string_method_{Method::Rc4};
};

}  // namespace patchy::pdf
