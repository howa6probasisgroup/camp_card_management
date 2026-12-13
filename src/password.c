#include "password.h"

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

// 有界检查避免为拒绝超长输入而扫描整个字符串；长度按字节计算。

/**
 * @brief 在有界范围内求密码长度。
 * @details 最多读取 `PASSWORD_MAX_BYTES` + 1 个字节，超长密码不会扫描整段内存。
 * @param[in] password 待求长度的明文密码；须非 NULL。
 * @return 密码字节数；超过 `PASSWORD_MAX_BYTES` 时返回更大的值。
 */
static size_t password_length(const char *password) {
  size_t length = 0;
  while (length <= PASSWORD_MAX_BYTES && password[length] != '\0') {
    length++;
  }
  return length;
}

/**
 * @brief 把 OpenSSL 错误队列映射为项目错误码。
 * @details 取出并清空错误队列；出现内存分配失败时返回 `APP_ERR_NO_MEMORY`，
 *          其余失败返回 `APP_ERR_IO`。
 * @return 对应的项目错误码。
 */
static AppResult crypto_failure() {
  AppResult result = APP_ERR_IO;
  unsigned long error;
  while ((error = ERR_get_error()) != 0) {
    if (ERR_GET_REASON(error) == ERR_R_MALLOC_FAILURE) {
      result = APP_ERR_NO_MEMORY;
    }
  }
  return result;
}

/**
 * @brief 用 PBKDF2-HMAC-SHA-256 从密码和盐派生字节序列。
 * @details 创建与校验必须使用同一迭代次数和输出长度，否则已有凭据无法通过校验。
 * @param[in] password 明文密码；只在调用期间使用。
 * @param[in] length 密码字节数。
 * @param[in] salt 盐。
 * @param[out] hash 接收派生值的缓冲区。
 * @return `APP_OK` 表示派生成功，否则返回 OpenSSL 错误映射后的结果。
 */
static AppResult derive(const char *password, const size_t length,
                        const unsigned char salt[PASSWORD_SALT_BYTES],
                        unsigned char hash[PASSWORD_HASH_BYTES]) {
  // 清除旧错误，防止把调用方遗留的错误误判为本次派生失败原因。

  ERR_clear_error();
  if (PKCS5_PBKDF2_HMAC(password, (int)length, salt, PASSWORD_SALT_BYTES,
                        PASSWORD_PBKDF2_ITERATIONS, EVP_sha256(),
                        PASSWORD_HASH_BYTES, hash) != 1) {
    return crypto_failure();
  }
  return APP_OK;
}

/**
 * @brief 把字节序列写成小写十六进制文本。
 * @details 写出 `2 * count` 个字符并补 NUL，`out` 容量须至少为 `2 * count + 1`。
 * @param[in] bytes 待编码的字节序列。
 * @param[in] count 字节数。
 * @param[out] out 接收十六进制文本的缓冲区。
 */
static void encode_hex(const unsigned char *bytes, const size_t count,
                       char *out) {
  static constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < count; i++) {
    out[2 * i] = digits[bytes[i] >> 4];
    out[2 * i + 1] = digits[bytes[i] & 15];
  }
  out[2 * count] = '\0';
}

/**
 * @brief 把小写十六进制字符转换为数值。
 * @details 大写 A-F 判为非法，与存储层写出的小写十六进制文本一致。
 * @param[in] value 待转换的字符。
 * @return 数值 0..15；不是小写十六进制字符时返回 -1。
 */
static int hex_digit(const unsigned char value) {
  if (value >= '0' && value <= '9') {
    return value - '0';
  }
  if (value >= 'a' && value <= 'f') {
    return value - 'a' + 10;
  }
  return -1;
}

/**
 * @brief 把小写十六进制文本解码为字节序列。
 * @details 要求 `text` 恰好是 `2 * count` 个小写十六进制字符。
 * @param[in] text 待解码的 NUL 结尾文本。
 * @param[in] count 要解码出的字节数。
 * @param[out] out 接收解码结果的缓冲区；失败时保持未写入。
 * @return 解码成功时返回 true；长度不符或含非法字符时返回 false。
 */
static bool decode_hex(const char *text, const size_t count,
                       unsigned char *out) {
  // 先确认长度，遇到短字符串时不访问其末尾 NUL 之后的内存。

  size_t length = 0;
  while (length < 2 * count && text[length] != '\0') {
    length++;
  }
  if (length != 2 * count || text[length] != '\0') {
    return false;
  }
  for (size_t i = 0; i < count; i++) {
    const int high = hex_digit((unsigned char)text[2 * i]);
    const int low = hex_digit((unsigned char)text[2 * i + 1]);
    if (high < 0 || low < 0) {
      return false;
    }
    out[i] = (unsigned char)((high << 4) | low);
  }
  return true;
}

AppResult password_create(const char *password,
                          char salt_hex_out[PASSWORD_SALT_HEX_LENGTH + 1],
                          char hash_hex_out[PASSWORD_HASH_HEX_LENGTH + 1]) {
  if (password == nullptr || salt_hex_out == nullptr ||
      hash_hex_out == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  const size_t length = password_length(password);
  if (length < PASSWORD_MIN_BYTES || length > PASSWORD_MAX_BYTES) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  unsigned char salt[PASSWORD_SALT_BYTES] = {0};
  unsigned char hash[PASSWORD_HASH_BYTES] = {0};
  ERR_clear_error();
  AppResult result;
  if (RAND_bytes(salt, sizeof salt) != 1) {
    result = crypto_failure();
  } else {
    result = derive(password, length, salt, hash);
  }

  // 全部操作成功后才写输出，随机源或派生失败不破坏调用方原值。

  if (result == APP_OK) {
    encode_hex(salt, sizeof salt, salt_hex_out);
    encode_hex(hash, sizeof hash, hash_hex_out);
  }
  OPENSSL_cleanse(salt, sizeof salt);
  OPENSSL_cleanse(hash, sizeof hash);
  return result;
}

AppResult password_verify(const char *password, const char *salt_hex,
                          const char *hash_hex) {
  if (password == nullptr || salt_hex == nullptr || hash_hex == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  const size_t length = password_length(password);
  if (length < PASSWORD_MIN_BYTES || length > PASSWORD_MAX_BYTES) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  unsigned char salt[PASSWORD_SALT_BYTES] = {0};
  unsigned char expected[PASSWORD_HASH_BYTES] = {0};
  unsigned char actual[PASSWORD_HASH_BYTES] = {0};
  // 凭据格式损坏时保持该结果：格式错误与密码错误必须区分。
  AppResult result = APP_ERR_INVALID_DATA;
  if (decode_hex(salt_hex, sizeof salt, salt) &&
      decode_hex(hash_hex, sizeof expected, expected)) {
    result = derive(password, length, salt, actual);
    // 恒定时间比较，不按字节提前返回，避免泄露匹配进度。
    if (result == APP_OK &&
        CRYPTO_memcmp(actual, expected, sizeof actual) != 0) {
      result = APP_ERR_AUTH_FAILED;
    }
  }
  OPENSSL_cleanse(salt, sizeof salt);
  OPENSSL_cleanse(expected, sizeof expected);
  OPENSSL_cleanse(actual, sizeof actual);
  return result;
}
