#ifndef SCOPE_LAB_TESTS_SECURITY_EPHEMERAL_TLS_CERT_H_
#define SCOPE_LAB_TESTS_SECURITY_EPHEMERAL_TLS_CERT_H_

#include <openssl/asn1.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

namespace scope_lab::test_support {

struct EphemeralTlsCertPaths {
  std::filesystem::path cert_path;
  std::filesystem::path key_path;
};

// Generates an ephemeral self-signed P-256 X.509 certificate and PEM private
// key inside `output_dir` (which should be a disposable mkdtemp directory) for
// offline HTTPS/WSS tests. Never commit generated .pem/.key/.crt files.
[[nodiscard]] inline EphemeralTlsCertPaths generate_ephemeral_self_signed_cert(
    const std::filesystem::path& output_dir,
    const std::string& common_name = "127.0.0.1") {
  struct FileCloser {
    void operator()(std::FILE* f) const noexcept {
      if (f != nullptr) {
        (void)std::fclose(f);
      }
    }
  };
  using EvpPkeyPtr = std::unique_ptr<EVP_PKEY, decltype(&::EVP_PKEY_free)>;
  using X509Ptr = std::unique_ptr<X509, decltype(&::X509_free)>;
  using FilePtr = std::unique_ptr<std::FILE, FileCloser>;

  EvpPkeyPtr pkey(::EVP_EC_gen("P-256"), &::EVP_PKEY_free);
  if (pkey == nullptr) {
    throw std::runtime_error("EVP_EC_gen(P-256) failed");
  }

  X509Ptr cert(::X509_new(), &::X509_free);
  if (cert == nullptr) {
    throw std::runtime_error("X509_new() failed");
  }

  if (::X509_set_version(cert.get(), 2L) != 1 ||
      ::ASN1_INTEGER_set(::X509_get_serialNumber(cert.get()), 1L) != 1 ||
      ::X509_gmtime_adj(::X509_getm_notBefore(cert.get()), -60L) == nullptr ||
      ::X509_gmtime_adj(::X509_getm_notAfter(cert.get()), 86400L) == nullptr ||
      ::X509_set_pubkey(cert.get(), pkey.get()) != 1) {
    throw std::runtime_error("Failed to populate X509 fields");
  }

  X509_NAME* name = ::X509_get_subject_name(cert.get());
  if (name == nullptr ||
      ::X509_NAME_add_entry_by_txt(
          name, "CN", MBSTRING_ASC,
          reinterpret_cast<const unsigned char*>(common_name.c_str()), -1, -1,
          0) != 1 ||
      ::X509_set_issuer_name(cert.get(), name) != 1) {
    throw std::runtime_error("Failed to set X509 subject/issuer CN");
  }

  X509V3_CTX v3_ctx;
  X509V3_set_ctx_nodb(&v3_ctx);
  ::X509V3_set_ctx(&v3_ctx, cert.get(), cert.get(), nullptr, nullptr, 0);
  const std::string san_value = "DNS:localhost,IP:127.0.0.1,IP:::1";
  std::unique_ptr<X509_EXTENSION, decltype(&::X509_EXTENSION_free)> san_ext(
      ::X509V3_EXT_conf_nid(nullptr, &v3_ctx, NID_subject_alt_name,
                            san_value.c_str()),
      &::X509_EXTENSION_free);
  if (san_ext == nullptr ||
      ::X509_add_ext(cert.get(), san_ext.get(), -1) != 1) {
    throw std::runtime_error("Failed to add X509 SAN extension");
  }

  if (::X509_sign(cert.get(), pkey.get(), ::EVP_sha256()) == 0) {
    throw std::runtime_error("X509_sign failed");
  }

  EphemeralTlsCertPaths out{
      .cert_path = output_dir / "ephemeral_server_cert.pem",
      .key_path = output_dir / "ephemeral_server_key.pem",
  };

  FilePtr key_file(std::fopen(out.key_path.c_str(), "wb"));
  if (key_file == nullptr ||
      ::PEM_write_PrivateKey(key_file.get(), pkey.get(), nullptr, nullptr, 0,
                             nullptr, nullptr) != 1) {
    throw std::runtime_error("Failed to write ephemeral private key PEM");
  }

  FilePtr cert_file(std::fopen(out.cert_path.c_str(), "wb"));
  if (cert_file == nullptr ||
      ::PEM_write_X509(cert_file.get(), cert.get()) != 1) {
    throw std::runtime_error("Failed to write ephemeral certificate PEM");
  }

  return out;
}

}  // namespace scope_lab::test_support

#endif  // SCOPE_LAB_TESTS_SECURITY_EPHEMERAL_TLS_CERT_H_
