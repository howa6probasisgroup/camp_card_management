#include "service_helpers.h"

#include <string.h>

/**
 * @brief 判断单个字节是否为 ASCII 数字。
 * @details 直接按 `char` 区间比较，不依赖区域设置；非 ASCII 字节（含取值为负的
 *          `char`）一律为 false。
 * @param[in] value 待判断的字节。
 * @return 位于 `0` 到 `9` 时返回 true，否则返回 false。
 */
static bool is_ascii_digit(const char value) {
  return value >= '0' && value <= '9';
}

/**
 * @brief 判断单个字节是否为 ASCII 字母。
 * @details 大小写都接受，同样不依赖区域设置；非 ASCII 字节一律为 false。
 * @param[in] value 待判断的字节。
 * @return 是 ASCII 字母时返回 true，否则返回 false。
 */
static bool is_ascii_letter(const char value) {
  return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z');
}

/**
 * @brief 判断单个字节是否为小写十六进制字符。
 * @details 大写 A-F 判为非法，与存储层写出的小写十六进制文本保持一致。
 * @param[in] value 待判断的字节。
 * @return 是小写十六进制字符时返回 true，否则返回 false。
 */
static bool is_lower_hex(const char value) {
  return is_ascii_digit(value) || (value >= 'a' && value <= 'f');
}

/**
 * @brief 在有界范围内求字符串长度。
 * @details 只读取 `text[0..maximum]`，超长输入不会扫描整段内存。`text` 须为
 *          非 NULL 的 NUL 结尾字符串。
 * @param[in] text 待求长度的字符串。
 * @param[in] maximum 允许的最大长度。
 * @return 字符串长度；超过 `maximum` 时返回大于 `maximum` 的值。
 */
static size_t bounded_length(const char *text, const size_t maximum) {
  size_t length = 0;
  while (length <= maximum && text[length] != '\0') {
    length++;
  }
  return length;
}

/**
 * @brief 判断字符串长度是否恰好为指定值。
 * @details 扫描同样受 `expected` 限制，超长输入立即判否，不会继续读取。
 * @param[in] text 待判断的字符串。
 * @param[in] expected 期望的字节数。
 * @return 长度恰好为 `expected` 时返回 true，否则返回 false。
 */
static bool exact_length(const char *text, const size_t expected) {
  return bounded_length(text, expected) == expected;
}

/**
 * @brief 判断文本是否恰好由指定数量的小写十六进制字符组成。
 * @details 用于校验盐和派生值；长度不符、出现大写字母或非十六进制字符都判否。
 * @param[in] text 待判断的文本。
 * @param[in] expected 期望的字符数。
 * @return 长度与字符集都符合时返回 true，否则返回 false。
 */
static bool lower_hex_has_length(const char *text, const size_t expected) {
  if (!exact_length(text, expected)) {
    return false;
  }
  for (size_t i = 0; i < expected; i++) {
    if (!is_lower_hex(text[i])) {
      return false;
    }
  }
  return true;
}

/**
 * @brief 严格校验 UTF-8 文本。
 * @details 拒绝过长编码、代理项、超出 Unicode 上限的码点、截断序列和孤立的后续
 *          字节，避免非法字节进入 JSON 和文件名。`text` 须为非 NULL 的 NUL
 *          结尾字符串。
 * @param[in] text 待校验的文本。
 * @param[in] maximum 允许的最大字节数。
 * @param[in] allow_empty 是否允许空字符串。
 * @return 文本合法时返回 true，否则返回 false。
 */
static bool utf8_text_is_valid(const char *text, const size_t maximum,
                               const bool allow_empty) {
  const size_t length = bounded_length(text, maximum);
  if (length > maximum || (!allow_empty && length == 0)) {
    return false;
  }

  size_t index = 0;
  while (index < length) {
    const unsigned char first = (unsigned char)text[index];
    // ASCII 单字节序列，无需检查续字节。
    if (first <= 0x7f) {
      index++;
      continue;
    }

    // 首字节决定后续字节数；0xe0、0xf0 抬高第二字节下界，0xed、0xf4 压低上界，
    // 用来排除过长编码、代理项和超出 Unicode 上限的码点。
    size_t continuation_count;
    unsigned char second_minimum = 0x80;
    unsigned char second_maximum = 0xbf;
    if (first >= 0xc2 && first <= 0xdf) {
      continuation_count = 1;
    } else if (first == 0xe0) {
      // E0 后接 80..9F 是过长编码，抬高第二字节下界。
      continuation_count = 2;
      second_minimum = 0xa0;
    } else if ((first >= 0xe1 && first <= 0xec) ||
               (first >= 0xee && first <= 0xef)) {
      continuation_count = 2;
    } else if (first == 0xed) {
      // ED 后接 A0..BF 落在代理项区间，压低第二字节上界。
      continuation_count = 2;
      second_maximum = 0x9f;
    } else if (first == 0xf0) {
      // F0 后接 80..8F 是过长编码，抬高第二字节下界。
      continuation_count = 3;
      second_minimum = 0x90;
    } else if (first >= 0xf1 && first <= 0xf3) {
      continuation_count = 3;
    } else if (first == 0xf4) {
      // F4 后接 90..BF 超出 U+10FFFF，压低第二字节上界。
      continuation_count = 3;
      second_maximum = 0x8f;
    } else {
      // 0x80..0xc1 与 0xf5..0xff 不能作首字节。
      return false;
    }

    // 剩余字节不足以容纳完整序列时判为截断，不读取 length 之外的字节。
    if (length - index <= continuation_count) {
      return false;
    }
    const unsigned char second = (unsigned char)text[index + 1];
    if (second < second_minimum || second > second_maximum) {
      return false;
    }
    for (size_t offset = 2; offset <= continuation_count; offset++) {
      const unsigned char continuation = (unsigned char)text[index + offset];
      if (continuation < 0x80 || continuation > 0xbf) {
        return false;
      }
    }
    index += continuation_count + 1;
  }
  return true;
}

/**
 * @brief 按字节判断两个字符串是否完全相同。
 * @details 先用 `expected` 的长度限制扫描，再做定长比较，超长的 `text` 不会被
 *          继续读取。`expected` 须非 NULL。
 * @param[in] text 待比较的字符串。
 * @param[in] expected 用于比较的字符串。
 * @return 按字节完全相同时返回 true，否则返回 false。
 */
static bool text_equals(const char *text, const char *expected) {
  const size_t expected_length = strlen(expected);
  return exact_length(text, expected_length) &&
         memcmp(text, expected, expected_length) == 0;
}

/**
 * @brief 校验学生资料的六个文本字段。
 * @details 顺序为学号、姓名、性别、院系、班级、电话。性别只接受三个固定字面量
 *          并按字节精确匹配，因此不再单独限制其长度。不访问存储，也不修改
 *          参数。
 * @param[in] student_id 学号。
 * @param[in] name 姓名。
 * @param[in] sex 性别。
 * @param[in] department 院系。
 * @param[in] class_name 班级。
 * @param[in] phone 电话。
 * @return 六个字段全部合法时返回 true，否则返回 false。
 */
static bool profile_fields_are_valid(const char *student_id, const char *name,
                                     const char *sex, const char *department,
                                     const char *class_name,
                                     const char *phone) {
  if (!service_student_id_is_valid(student_id) ||
      !utf8_text_is_valid(name, NAME_MAX_BYTES, false) ||
      (!text_equals(sex, "男") && !text_equals(sex, "女") &&
       !text_equals(sex, "其他"))) {
    return false;
  }
  return utf8_text_is_valid(department, DEPARTMENT_MAX_BYTES, false) &&
         utf8_text_is_valid(class_name, CLASS_NAME_MAX_BYTES, false) &&
         service_phone_is_valid(phone);
}

bool service_username_is_valid(const char *username) {
  if (username == nullptr) {
    return false;
  }
  const size_t length = bounded_length(username, USERNAME_MAX_BYTES);
  if (length == 0 || length > USERNAME_MAX_BYTES) {
    return false;
  }
  for (size_t i = 0; i < length; i++) {
    const char value = username[i];
    if (!is_ascii_letter(value) && !is_ascii_digit(value) && value != '_' &&
        value != '-' && value != '.') {
      return false;
    }
  }
  return true;
}

bool service_password_is_valid(const char *password) {
  if (password == nullptr) {
    return false;
  }
  const size_t length = bounded_length(password, PASSWORD_MAX_BYTES);
  return length >= PASSWORD_MIN_BYTES && length <= PASSWORD_MAX_BYTES;
}

bool service_student_id_is_valid(const char *student_id) {
  if (student_id == nullptr || !exact_length(student_id, STUDENT_ID_LENGTH)) {
    return false;
  }
  for (size_t i = 0; i < STUDENT_ID_LENGTH; i++) {
    if (!is_ascii_digit(student_id[i])) {
      return false;
    }
  }
  return true;
}

bool service_name_is_valid(const char *name) {
  return utf8_text_is_valid(name, NAME_MAX_BYTES, false);
}

bool service_phone_is_valid(const char *phone) {
  if (phone == nullptr ||
      bounded_length(phone, PHONE_MAX_BYTES) > PHONE_MAX_BYTES) {
    return false;
  }
  for (const char *cursor = phone; *cursor != '\0'; cursor++) {
    if (!is_ascii_digit(*cursor) && *cursor != '+' && *cursor != '-' &&
        *cursor != ' ') {
      return false;
    }
  }
  return true;
}

bool service_profile_is_valid(const StudentProfileInput *profile) {
  return profile != nullptr &&
         profile_fields_are_valid(profile->student_id, profile->name,
                                  profile->sex, profile->department,
                                  profile->class_name, profile->phone);
}

bool service_account_is_valid(const Account *account) {
  if (account == nullptr || !service_username_is_valid(account->username) ||
      !lower_hex_has_length(account->password_salt_hex,
                            PASSWORD_SALT_HEX_LENGTH) ||
      !lower_hex_has_length(account->password_hash_hex,
                            PASSWORD_HASH_HEX_LENGTH)) {
    return false;
  }

  // 角色决定学号字段的合法取值：卡用户须绑定学号，其余角色须为空字符串。
  switch (account->role) {
  case ROLE_CARD_USER:
    return service_student_id_is_valid(account->student_id);
  case ROLE_ADMIN:
  case ROLE_CARD_CLERK:
    return account->student_id[0] == '\0';
  default:
    return false;
  }
}

bool service_student_record_is_valid(const StudentCardRecord *record) {
  return record != nullptr && record->balance_cents >= 0 &&
         (record->status == CARD_STATUS_ACTIVE ||
          record->status == CARD_STATUS_FROZEN) &&
         profile_fields_are_valid(record->student_id, record->name, record->sex,
                                  record->department, record->class_name,
                                  record->phone);
}

void service_copy_text(char *destination, const size_t capacity,
                       const char *source) {
  const size_t length = strlen(source);
  // 容量不足以容纳末尾 NUL 时整体放弃，不做截断，destination 保持原值。
  if (capacity == 0 || length + 1 > capacity) {
    return;
  }
  memcpy(destination, source, length + 1);
}
