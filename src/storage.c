#include "storage.h"
#include "file_access.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <yyjson.h>

static char *accounts_dir, *students_dir, *names_dir;
static constexpr char alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static const char *roles[] = {"admin", "card_user", "card_clerk"};

/**
 * @brief 在有界范围内求字符串长度。
 * @details 最多读取 `max` + 1 个字节，超长输入不会扫描整段内存。`s` 为 NULL 时
 *          返回 `max` + 1，调用方按超限处理。
 * @param[in] s 待求长度的 NUL 结尾字符串；允许为 NULL。
 * @param[in] max 允许的最大长度。
 * @return 字符串长度；超过 `max` 或 `s` 为 NULL 时返回 `max` + 1。
 */
static size_t bounded_length(const char *s, const size_t max) {
  size_t n = 0;
  if (!s)
    return max + 1;
  while (n <= max && s[n])
    n++;
  return n;
}

/**
 * @brief 判断字符串是否恰好由 ASCII 数字组成。
 * @details 长度必须恰好为 `n`，且每个字节都落在 `0` 到 `9` 之间。
 * @param[in] s 待判断的 NUL 结尾字符串。
 * @param[in] n 要求的字节数。
 * @return 长度恰好为 `n` 且全为 ASCII 数字时返回 true，否则返回 false。
 */
static bool digits(const char *s, const size_t n) {
  if (bounded_length(s, n) != n)
    return false;
  for (size_t i = 0; i < n; i++)
    if (s[i] < '0' || s[i] > '9')
      return false;
  return true;
}

/**
 * @brief 判断用户名是否符合账号模型。
 * @details 规则与业务层一致：长度为 1..`USERNAME_MAX_BYTES` 字节，只含 ASCII
 *          字母、数字、`_`、`-` 和 `.`，区分大小写。
 * @param[in] s 待判断的 NUL 结尾用户名。
 * @return 符合格式时返回 true，否则返回 false。
 */
static bool username_valid(const char *s) {
  const size_t n = bounded_length(s, USERNAME_MAX_BYTES);
  if (!n || n > USERNAME_MAX_BYTES)
    return false;
  for (size_t i = 0; i < n; i++) {
    const char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
      return false;
  }
  return true;
}

/**
 * @brief 判断字符串是否恰好由小写十六进制字符组成。
 * @details 用于校验盐和派生值；大写字母判为非法。
 * @param[in] s 待判断的 NUL 结尾字符串。
 * @param[in] n 要求的字符数。
 * @return 长度恰好为 `n` 且全为小写十六进制字符时返回 true，否则返回 false。
 */
static bool hex_valid(const char *s, const size_t n) {
  if (bounded_length(s, n) != n)
    return false;
  for (size_t i = 0; i < n; i++)
    if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
      return false;
  return true;
}

/* 严格 UTF-8：排除过长编码、代理项及超出 Unicode 上限的码点。 */
static bool text_valid(const char *s, const size_t max, const bool empty) {
  const size_t n = bounded_length(s, max);
  if (n > max || (!empty && !n))
    return false;
  for (size_t i = 0; i < n;) {
    const unsigned char c = (unsigned char)s[i++];
    // ASCII 单字节序列，无需检查续字节。
    if (c < 0x80)
      continue;
    // count 是首字节之后的续字节数；low 与 high 是第二个字节的允许区间，默认
    // 0x80..0xbf，由首字节决定是否收窄。
    unsigned count, low = 0x80, high = 0xbf;
    if (c >= 0xc2 && c <= 0xdf)
      // 两字节序列；0xc0 与 0xc1 只能产生过长编码，不在此列。
      count = 1;
    else if (c >= 0xe0 && c <= 0xef) {
      count = 2;
      // E0 后接 80..9F 是过长编码，抬高下界到 A0。
      if (c == 0xe0)
        low = 0xa0;
      // ED 后接 A0..BF 落在代理项区间，压低上界到 9F。
      if (c == 0xed)
        high = 0x9f;
    } else if (c >= 0xf0 && c <= 0xf4) {
      count = 3;
      // F0 后接 80..8F 是过长编码，抬高下界到 90。
      if (c == 0xf0)
        low = 0x90;
      // F4 后接 90..BF 超出 U+10FFFF，压低上界到 8F。
      if (c == 0xf4)
        high = 0x8f;
    } else
      // 0x80..0xc1 是孤立续字节或过长编码首字节，0xf5..0xff 超出合法范围。
      return false;
    // 先确认剩余字节够用再取第二个字节，避免越界读取；截断序列在此判否。
    if (n - i < count || (unsigned char)s[i] < low ||
        (unsigned char)s[i] > high)
      return false;
    // 其余续字节只需落在 0x80..0xbf。
    for (unsigned j = 1; j < count; j++)
      if ((unsigned char)s[i + j] < 0x80 || (unsigned char)s[i + j] > 0xbf)
        return false;
    i += count;
  }
  return true;
}

/**
 * @brief 按账号模型校验记录。
 * @details 依次检查用户名格式、盐与派生值的小写十六进制长度、角色范围，以及
 *          角色与学号的对应关系。
 * @param[in] a 待校验的账号记录。
 * @return 全部字段合法时返回 true，否则返回 false。
 */
static bool account_valid(const Account *a) {
  return a && username_valid(a->username) &&
         hex_valid(a->password_salt_hex, PASSWORD_SALT_HEX_LENGTH) &&
         hex_valid(a->password_hash_hex, PASSWORD_HASH_HEX_LENGTH) &&
         a->role >= ROLE_ADMIN && a->role <= ROLE_CARD_CLERK &&
         (a->role == ROLE_CARD_USER ? digits(a->student_id, STUDENT_ID_LENGTH)
                                    : a->student_id[0] == '\0');
}

/**
 * @brief 按主记录模型校验记录。
 * @details 检查学号、各文本字段、性别取值、余额非负和状态取值，末尾逐字节检查
 *          电话字符集。
 * @param[in] r 待校验的学生校园卡主记录。
 * @return 全部字段合法时返回 true，否则返回 false。
 */
static bool record_valid(const StudentCardRecord *r) {
  if (!r || !digits(r->student_id, STUDENT_ID_LENGTH) ||
      !text_valid(r->name, NAME_MAX_BYTES, false) ||
      !text_valid(r->department, DEPARTMENT_MAX_BYTES, false) ||
      !text_valid(r->class_name, CLASS_NAME_MAX_BYTES, false) ||
      !text_valid(r->sex, SEX_MAX_BYTES, false) ||
      (strcmp(r->sex, "男") != 0 && strcmp(r->sex, "女") != 0 &&
       strcmp(r->sex, "其他") != 0) ||
      bounded_length(r->phone, PHONE_MAX_BYTES) > PHONE_MAX_BYTES ||
      r->balance_cents < 0 ||
      (r->status != CARD_STATUS_ACTIVE && r->status != CARD_STATUS_FROZEN))
    return false;
  for (const char *s = r->phone; *s; s++)
    if (!((*s >= '0' && *s <= '9') || *s == '+' || *s == '-' || *s == ' '))
      return false;
  return true;
}

/**
 * @brief 把原始字节编码成无填充 Base64URL。
 * @details 使用文件级 `alphabet`，不补 `=`；写入 `out` 后补 NUL。
 * @param[in] text 待编码的 NUL 结尾文本，按原始字节处理。
 * @param[out] out 接收编码结果的缓冲区。
 */
static void encode(const char *text, char *out) {
  auto const s = (const unsigned char *)text;
  const size_t n = strlen(text);
  size_t k = 0;
  // 每 3 个字节拼成 24 位，再切成 4 个 6 位组查表；尾部不足 3 个字节时按实际
  // 字节数输出 2 或 3 个字符，不补 '='。
  for (size_t i = 0; i < n; i += 3) {
    // 缺失的尾部字节按 0 参与移位，但不对应输出字符。
    unsigned v = (unsigned)s[i] << 16;
    if (i + 1 < n)
      v |= (unsigned)s[i + 1] << 8;
    if (i + 2 < n)
      v |= s[i + 2];
    // 本组至少有 1 个字节，因此前两个 6 位组总是输出。
    out[k++] = alphabet[v >> 18];
    out[k++] = alphabet[(v >> 12) & 63];
    if (i + 1 < n)
      out[k++] = alphabet[(v >> 6) & 63];
    if (i + 2 < n)
      out[k++] = alphabet[v & 63];
  }
  out[k] = '\0';
}

/**
 * @brief 复制 NUL 结尾字符串。
 * @details 副本归调用方所有，须用 `free` 释放。
 * @param[in] s 待复制的字符串；允许为 NULL。
 * @return 新分配的副本；`s` 为 NULL 或分配失败时返回 NULL。
 */
static char *duplicate_string(const char *s) {
  if (!s)
    return nullptr;
  const size_t n = strlen(s);
  char *copy = malloc(n + 1);
  if (copy)
    memcpy(copy, s, n + 1);
  return copy;
}

/**
 * @brief 用 `/` 连接目录与后缀生成路径。
 * @details 新字符串归调用方所有，须用 `free` 释放；长度相加溢出时不分配。
 * @param[in] root 目录部分。
 * @param[in] suffix 后缀部分。
 * @return 新分配的路径；长度溢出或分配失败时返回 NULL。
 */
static char *path_with_suffix(const char *root, const char *suffix) {
  const size_t a = strlen(root);
  const size_t b = strlen(suffix);
  if (a > SIZE_MAX - b - 2)
    return nullptr;
  char *p = malloc(a + b + 2);
  if (p)
    snprintf(p, a + b + 2, "%s/%s", root, suffix);
  return p;
}

/**
 * @brief 把用户名的每个字节写成两个小写十六进制字符。
 * @details `out` 容量须至少为 2 * 用户名长度 + 1。
 * @param[in] username 待编码的 NUL 结尾用户名。
 * @param[out] out 接收小写十六进制文本的缓冲区。
 */
static void hex_encode_username(const char *username, char *out) {
  static constexpr char hex_digits[] = "0123456789abcdef";
  size_t k = 0;
  for (size_t i = 0; username[i]; i++) {
    const unsigned char c = (unsigned char)username[i];
    out[k++] = hex_digits[c >> 4];
    out[k++] = hex_digits[c & 0x0f];
  }
  out[k] = '\0';
}

/**
 * @brief 生成账号文件路径。
 * @details 文件名为用户名逐字节的小写十六进制加 `.json`，置于账号目录下。
 * @param[in] username 账号用户名。
 * @return 新分配的路径，归调用方所有；分配失败时返回 NULL。
 */
static char *account_path(const char *username) {
  char encoded[2 * USERNAME_MAX_BYTES + 6];
  hex_encode_username(username, encoded);
  strcat(encoded, ".json");
  return path_with_suffix(accounts_dir, encoded);
}

/**
 * @brief 生成主记录路径。
 * @details 学号按 2-2-2-1-2 分组成子目录，文件名为末两位加 `.json`。
 * @param[in] id 学生学号。
 * @return 新分配的路径，归调用方所有；分配失败时返回 NULL。
 */
static char *record_path(const char *id) {
  char suffix[32];
  // 学号按 2-2-2-1-2 分成四级目录加文件名：前四级共占 7 位，末两位作文件名。
  // 逐级切分把单目录下的条目数限制在 100 以内，避免目录过大。
  snprintf(suffix, sizeof(suffix), "%.2s/%.2s/%.2s/%.1s/%.2s.json", id, id + 2,
           id + 4, id + 6, id + 7);
  return path_with_suffix(students_dir, suffix);
}

/**
 * @brief 生成姓名索引目录路径。
 * @details 姓名的 Base64URL 文本每两个字符一级，末尾单字符单独一级。
 * @param[in] name 学生姓名。
 * @return 新分配的路径，归调用方所有；分配失败时返回 NULL。
 */
static char *name_path(const char *name) {
  char encoded[4 * ((NAME_MAX_BYTES + 2) / 3) + 1], suffix[256];
  encode(name, encoded);
  size_t k = 0;
  // 编码文本每两个字符一级插入 '/'，把每级目录的条目数限制在 64 以内；末尾
  // 只剩一个字符时单独成一级。
  for (size_t i = 0; encoded[i]; i++) {
    if (i && i % 2 == 0)
      suffix[k++] = '/';
    suffix[k++] = encoded[i];
  }
  suffix[k] = '\0';
  return path_with_suffix(names_dir, suffix);
}

/**
 * @brief 判断路径是否为形状合规的姓名索引目录。
 * @details 必须位于姓名索引根目录下，每级 1 到 2 个 Base64URL 字符且总长至少
 *          为 2。枚举索引目录时用它过滤非索引条目。
 * @param[in] path 待判断的目录路径。
 * @return 形状合规时返回 true，否则返回 false。
 */
static bool name_index_directory_valid(const char *path) {
  const size_t root_length = strlen(names_dir);
  // 必须恰好以索引根目录加 '/' 开头，否则可能是别的目录。
  if (strncmp(path, names_dir, root_length) != 0 || path[root_length] != '/')
    return false;

  const char *component = path + root_length + 1;
  if (!*component)
    return false;

  size_t encoded_length = 0;
  while (*component) {
    size_t component_length = 0;
    // 逐级检查：字符必须来自 Base64URL 字母表，每级 1 到 2 个字符。
    while (*component && *component != '/') {
      if (!strchr(alphabet, *component))
        return false;
      component_length++;
      component++;
    }
    if (component_length < 1 || component_length > 2)
      return false;
    encoded_length += component_length;
    // 只有满两个字符的级后面才能再跟下一级；单字符级必须是最后一级，且其后
    // 不能有 '/'。
    if (*component == '/' && (component_length != 2 || !*++component))
      return false;
  }
  // 编码文本至少两个字符，对应至少 1 个字节的姓名。
  return encoded_length >= 2;
}

/**
 * @brief 确认存储已初始化且目录仍然可用。
 * @details 未初始化返回 `APP_ERR_INVALID_ARGUMENT`；任一目录缺失或已不是目录
 *          返回 `APP_ERR_IO`。
 * @return `APP_OK` 表示三个目录都可访问，否则返回上述错误之一。
 */
static AppResult ready() {
  if (!accounts_dir)
    return APP_ERR_INVALID_ARGUMENT;
  const char *dirs[] = {accounts_dir, students_dir, names_dir};
  for (size_t i = 0; i < 3; i++) {
    FileAccessKind kind;
    const AppResult r = file_access_kind(dirs[i], &kind);
    if (r != APP_OK || kind != FILE_ACCESS_DIRECTORY)
      return r == APP_ERR_NO_MEMORY ? r : APP_ERR_IO;
  }
  return APP_OK;
}

AppResult storage_init(const char *data_dir) {
  // accounts_dir 非空表示尚未 shutdown，重复初始化按参数无效拒绝。
  if (!data_dir || !*data_dir || accounts_dir)
    return APP_ERR_INVALID_ARGUMENT;
  char *a = path_with_suffix(data_dir, "accounts");
  char *s = path_with_suffix(data_dir, "students");
  char *n = path_with_suffix(data_dir, "indexes/name");
  AppResult r = a && s && n ? APP_OK : APP_ERR_NO_MEMORY;
  if (r == APP_OK)
    r = file_access_make_directories(a);
  if (r == APP_OK)
    r = file_access_make_directories(s);
  if (r == APP_OK)
    r = file_access_make_directories(n);
  // 任一目录创建失败都不保留部分状态，释放已分配的三条路径。
  if (r != APP_OK) {
    free(a);
    free(s);
    free(n);
    return r;
  }
  accounts_dir = a;
  students_dir = s;
  names_dir = n;
  return APP_OK;
}

AppResult storage_shutdown() {
  free(accounts_dir);
  free(students_dir);
  free(names_dir);
  // 置空后重复调用是空操作，再次初始化也不会被旧状态拒绝。
  accounts_dir = students_dir = names_dir = nullptr;
  return APP_OK;
}

/* 对象键逐个匹配，避免只检查数量而漏过“重复键替代必需键”。 */
static bool object_fields(const yyjson_val *obj, const char *const *fields,
                          const size_t count) {
  if (!yyjson_is_obj(obj) || yyjson_obj_size(obj) != count)
    return false;
  // seen 的第 i 位记录 fields[i] 是否已出现，用它同时检出重复键和缺失键。
  unsigned seen = 0;
  yyjson_obj_iter iter = yyjson_obj_iter_with(obj);
  yyjson_val *key;
  while ((key = yyjson_obj_iter_next(&iter))) {
    size_t i;
    for (i = 0; i < count; i++)
      if (yyjson_equals_str(key, fields[i]))
        break;
    // 键不在字段表里，或同一字段出现第二次。
    if (i == count || seen & (1u << i))
      return false;
    seen |= 1u << i;
  }
  // 键数已等于 count 且无重复，因此每个字段都恰好出现一次。
  return seen == (1u << count) - 1;
}

/**
 * @brief 取出 JSON 字符串字段并复制到定容缓冲区。
 * @details 键缺失、值不是字符串、长度不小于 `capacity` 或内含 NUL 时不写入
 *          `out`。
 * @param[in] obj JSON 对象。
 * @param[in] key 字段名。
 * @param[out] out 接收字段内容的缓冲区；失败时保持原值。
 * @param[in] capacity `out` 的字节容量，含末尾 NUL。
 * @return 复制成功时返回 true，否则返回 false。
 */
static bool get_text(const yyjson_val *obj, const char *key, char *out,
                     const size_t capacity) {
  const yyjson_val *v = yyjson_obj_get(obj, key);
  if (!yyjson_is_str(v))
    return false;
  const size_t n = yyjson_get_len(v);
  const char *s = yyjson_get_str(v);
  if (n >= capacity || memchr(s, '\0', n))
    return false;
  memcpy(out, s, n);
  out[n] = '\0';
  return true;
}

/**
 * @brief 读取并解析 JSON 文档。
 * @details 解析失败按错误码映射为 `APP_ERR_NO_MEMORY` 或 `APP_ERR_INVALID_DATA`。
 * @param[in] path 要读取的文件路径。
 * @param[out] out 成功时接收解析后的文档，归调用方所有，须用 `yyjson_doc_free`
 *             释放。
 * @return `APP_OK` 表示解析成功，否则返回读取或解析的错误码。
 */
static AppResult read_document(const char *path, yyjson_doc **out) {
  char *data;
  size_t size;
  const AppResult r = file_access_read(path, &data, &size);
  if (r != APP_OK)
    return r;
  yyjson_read_err error;
  yyjson_doc *doc = yyjson_read_opts(data, size, 0, nullptr, &error);
  file_access_free(data);
  if (!doc)
    return error.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION
               ? APP_ERR_NO_MEMORY
               : APP_ERR_INVALID_DATA;
  *out = doc;
  return APP_OK;
}

/**
 * @brief 从指定路径读取账号。
 * @details 核对字段集合、账号模型和用户名主键，任一不符都按数据损坏处理。
 * @param[in] path 账号文件路径。
 * @param[in] username 期望的用户名主键。
 * @param[out] out 成功时接收账号记录。
 * @return `APP_OK` 表示读取成功；字段、模型或主键不符返回
 *         `APP_ERR_INVALID_DATA`，其余错误按原结果传播。
 */
static AppResult account_read_path(const char *path, const char *username,
                                   Account *out) {
  yyjson_doc *doc;
  const AppResult result = read_document(path, &doc);
  if (result != APP_OK)
    return result;
  const yyjson_val *obj = yyjson_doc_get_root(doc);
  static const char *const fields[] = {"username", "password_salt",
                                       "password_hash", "role", "student_id"};
  Account a = {};
  char role[16];
  bool ok = object_fields(obj, fields, 5) &&
            get_text(obj, "username", a.username, sizeof(a.username)) &&
            get_text(obj, "password_salt", a.password_salt_hex,
                     sizeof(a.password_salt_hex)) &&
            get_text(obj, "password_hash", a.password_hash_hex,
                     sizeof(a.password_hash_hex)) &&
            get_text(obj, "role", role, sizeof(role)) &&
            get_text(obj, "student_id", a.student_id, sizeof(a.student_id));
  if (ok) {
    // 先置为非法值，匹配不到任何角色名时保持非法并由模型校验拒绝。
    a.role = (UserRole)-1;
    for (int i = 0; i < 3; i++)
      if (!strcmp(role, roles[i]))
        a.role = (UserRole)i;
    ok = account_valid(&a) && !strcmp(a.username, username);
  }
  yyjson_doc_free(doc);
  if (!ok)
    return APP_ERR_INVALID_DATA;
  *out = a;
  return APP_OK;
}

AppResult storage_account_load(const char *username, Account *out) {
  if (!out || !username_valid(username))
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  if (r != APP_OK)
    return r;
  char *path = account_path(username);
  if (!path)
    return APP_ERR_NO_MEMORY;
  r = account_read_path(path, username, out);
  free(path);
  return r;
}

/**
 * @brief 从指定路径读取主记录。
 * @details 核对字段集合、主记录模型和学号主键，任一不符都按数据损坏处理。
 * @param[in] path 主记录文件路径。
 * @param[in] id 期望的学号主键。
 * @param[out] out 成功时接收学生校园卡主记录。
 * @return `APP_OK` 表示读取成功；字段、模型或主键不符返回
 *         `APP_ERR_INVALID_DATA`，其余错误按原结果传播。
 */
static AppResult record_read_path(const char *path, const char *id,
                                  StudentCardRecord *out) {
  yyjson_doc *doc;
  const AppResult result = read_document(path, &doc);
  if (result != APP_OK)
    return result;
  const yyjson_val *obj = yyjson_doc_get_root(doc);
  static const char *const fields[] = {"student_id",    "name",       "sex",
                                       "department",    "class_name", "phone",
                                       "balance_cents", "status"};
  StudentCardRecord r = {};
  char status[16];
  bool ok = object_fields(obj, fields, 8) &&
            get_text(obj, "student_id", r.student_id, sizeof(r.student_id)) &&
            get_text(obj, "name", r.name, sizeof(r.name)) &&
            get_text(obj, "sex", r.sex, sizeof(r.sex)) &&
            get_text(obj, "department", r.department, sizeof(r.department)) &&
            get_text(obj, "class_name", r.class_name, sizeof(r.class_name)) &&
            get_text(obj, "phone", r.phone, sizeof(r.phone)) &&
            get_text(obj, "status", status, sizeof(status));
  const yyjson_val *balance = yyjson_obj_get(obj, "balance_cents");
  if (ok) {
    ok = yyjson_is_int(balance) &&
         (yyjson_is_uint(balance) ? yyjson_get_uint(balance) <= INT64_MAX
                                  : yyjson_get_sint(balance) >= 0);
    if (ok) {
      r.balance_cents = yyjson_get_sint(balance);
      // 未知的状态文本映射为非法值，由模型校验拒绝。
      r.status = !strcmp(status, "active")   ? CARD_STATUS_ACTIVE
                 : !strcmp(status, "frozen") ? CARD_STATUS_FROZEN
                                             : (CardStatus)-1;
      ok = record_valid(&r) && !strcmp(r.student_id, id);
    }
  }
  yyjson_doc_free(doc);
  if (!ok)
    return APP_ERR_INVALID_DATA;
  *out = r;
  return APP_OK;
}

AppResult storage_record_load(const char *id, StudentCardRecord *out) {
  if (!out || !digits(id, STUDENT_ID_LENGTH))
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  if (r != APP_OK)
    return r;
  char *path = record_path(id);
  if (!path)
    return APP_ERR_NO_MEMORY;
  r = record_read_path(path, id, out);
  free(path);
  return r;
}

/**
 * @brief 序列化文档并写入文件。
 * @details `create_parent` 为 true 时先创建缺失的父目录。直接写入，不提供原子
 *          提交或回滚。
 * @param[in] path 要写入的文件路径。
 * @param[in] doc 待序列化的文档。
 * @param[in] create_parent 是否在写入前补建父目录。
 * @return `APP_OK` 表示写入成功，否则返回序列化、建目录或写入的错误码。
 */
static AppResult write_document(const char *path, const yyjson_mut_doc *doc,
                                const bool create_parent) {
  size_t size;
  yyjson_write_err error;
  char *data =
      yyjson_mut_write_opts(doc, YYJSON_WRITE_PRETTY, nullptr, &size, &error);
  if (!data)
    return error.code == YYJSON_WRITE_ERROR_MEMORY_ALLOCATION
               ? APP_ERR_NO_MEMORY
               : APP_ERR_INVALID_ARGUMENT;
  AppResult r = APP_OK;
  if (create_parent) {
    // 临时截断到父目录，创建后立即恢复，path 本身不保留修改。
    char *last = strrchr(path, '/');
    *last = '\0';
    r = file_access_make_directories(path);
    *last = '/';
  }
  if (r == APP_OK)
    r = file_access_write(path, data, size);
  free(data);
  return r;
}

AppResult storage_account_save(const Account *a) {
  if (!account_valid(a))
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  if (r != APP_OK)
    return r;
  char *path = account_path(a->username);
  if (!path)
    return APP_ERR_NO_MEMORY;
  // 覆盖前核对实际记录的用户名，主键不符时不得截断现有数据。
  Account existing;
  // 目标文件不存在表示新建，不是错误；其他读取失败不能覆盖。
  r = account_read_path(path, a->username, &existing);
  if (r != APP_OK && r != APP_ERR_NOT_FOUND) {
    free(path);
    return r;
  }
  yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
  if (!path || !doc) {
    free(path);
    yyjson_mut_doc_free(doc);
    return APP_ERR_NO_MEMORY;
  }
  yyjson_mut_val *obj = yyjson_mut_obj(doc);
  yyjson_mut_doc_set_root(doc, obj);
  const bool ok =
      obj && yyjson_mut_obj_add_str(doc, obj, "username", a->username) &&
      yyjson_mut_obj_add_str(doc, obj, "password_salt", a->password_salt_hex) &&
      yyjson_mut_obj_add_str(doc, obj, "password_hash", a->password_hash_hex) &&
      yyjson_mut_obj_add_str(doc, obj, "role", roles[a->role]) &&
      yyjson_mut_obj_add_str(doc, obj, "student_id", a->student_id);
  r = ok ? write_document(path, doc, false) : APP_ERR_NO_MEMORY;
  yyjson_mut_doc_free(doc);
  free(path);
  return r;
}

AppResult storage_record_save(const StudentCardRecord *record) {
  if (!record_valid(record))
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  if (r != APP_OK)
    return r;
  char *path = record_path(record->student_id);
  yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
  if (!path || !doc) {
    free(path);
    yyjson_mut_doc_free(doc);
    return APP_ERR_NO_MEMORY;
  }
  yyjson_mut_val *obj = yyjson_mut_obj(doc);
  yyjson_mut_doc_set_root(doc, obj);
  const bool ok =
      obj &&
      yyjson_mut_obj_add_str(doc, obj, "student_id", record->student_id) &&
      yyjson_mut_obj_add_str(doc, obj, "name", record->name) &&
      yyjson_mut_obj_add_str(doc, obj, "sex", record->sex) &&
      yyjson_mut_obj_add_str(doc, obj, "department", record->department) &&
      yyjson_mut_obj_add_str(doc, obj, "class_name", record->class_name) &&
      yyjson_mut_obj_add_str(doc, obj, "phone", record->phone) &&
      yyjson_mut_obj_add_sint(doc, obj, "balance_cents",
                              record->balance_cents) &&
      yyjson_mut_obj_add_str(doc, obj, "status",
                             record->status == CARD_STATUS_ACTIVE ? "active"
                                                                  : "frozen");
  // 主记录按分组存放，父目录可能尚未创建，写入前补建。
  r = ok ? write_document(path, doc, true) : APP_ERR_NO_MEMORY;
  yyjson_mut_doc_free(doc);
  free(path);
  return r;
}

AppResult storage_account_delete(const char *username) {
  if (!username_valid(username))
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  if (r != APP_OK)
    return r;
  char *path = account_path(username);
  if (!path)
    return APP_ERR_NO_MEMORY;
  // 删除前核对实际记录的用户名，防止路径指向其他账号。
  Account existing;
  r = account_read_path(path, username, &existing);
  if (r == APP_OK)
    r = file_access_remove(path);
  free(path);
  return r;
}

/* 文件名必须是由有效用户名生成的规范小写十六进制加
 * .json，非规范条目不参与记录。 */
static bool account_filename(const char *name, char *username) {
  const size_t len = strlen(name);
  // 规范文件名是「偶数个小写十六进制字符」加 .json，最短对应 1 字节的用户名。
  if (len < 7 || strcmp(name + len - 5, ".json") != 0)
    return false;
  const size_t hex_len = len - 5;
  // 十六进制部分必须是偶数长度，且不超过用户名上限的两倍。
  if (hex_len % 2 != 0 || hex_len > 2 * USERNAME_MAX_BYTES)
    return false;
  size_t k = 0;
  // 逐对解码回原始字节，任何非小写十六进制字符都判为非规范。
  for (size_t i = 0; i < hex_len; i += 2) {
    const char c1 = name[i];
    const char c2 = name[i + 1];
    const int v1 = c1 >= '0' && c1 <= '9'   ? c1 - '0'
                   : c1 >= 'a' && c1 <= 'f' ? c1 - 'a' + 10
                                            : -1;
    const int v2 = c2 >= '0' && c2 <= '9'   ? c2 - '0'
                   : c2 >= 'a' && c2 <= 'f' ? c2 - 'a' + 10
                                            : -1;
    if (v1 < 0 || v2 < 0)
      return false;
    const char byte = (char)((v1 << 4) | v2);
    // 解码出 NUL 会截断用户名，使文件名无法还原为原用户名。
    if (!byte)
      return false;
    username[k++] = byte;
  }
  username[k] = '\0';
  // 解码结果还必须是合法用户名，否则该文件名不对应任何账号。
  return username_valid(username);
}

/**
 * @brief 账号目录枚举回调。
 * @details 只加载文件名规范且类型为普通文件的账号，其余条目跳过。
 * @param[in] name 当前条目的名称。
 * @param[in] kind 当前条目的文件系统类型。
 * @param[in,out] context 接收账号的 `AccountList`。
 * @return `APP_OK` 表示继续枚举；加载失败或追加失败时返回对应错误码。
 */
static AppResult visit_account(const char *name, const FileAccessKind kind,
                               void *context) {
  char username[USERNAME_MAX_BYTES + 1];
  if (kind != FILE_ACCESS_REGULAR || !account_filename(name, username))
    return APP_OK;
  Account a;
  AppResult r = storage_account_load(username, &a);
  if (r == APP_OK && !account_list_append(context, &a))
    r = APP_ERR_NO_MEMORY;
  return r;
}

AppResult storage_account_list(AccountList *out) {
  if (!out || out->head || out->tail || out->size)
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  // 枚举中途失败时清空列表，调用方不会拿到不完整的结果。
  if (r == APP_OK)
    r = file_access_visit_directory(accounts_dir, visit_account, out);
  if (r != APP_OK)
    account_list_clear(out);
  return r;
}

AppResult storage_account_count(size_t *out_count) {
  if (!out_count)
    return APP_ERR_INVALID_ARGUMENT;
  AccountList list = {};
  const AppResult r = storage_account_list(&list);
  // 计数只需要数量，列表随即释放；失败时 *out_count 保持原值。
  if (r == APP_OK)
    *out_count = list.size;
  account_list_clear(&list);
  return r;
}

typedef struct {
  const char *path;
  unsigned depth;
  char id[STUDENT_ID_LENGTH + 1];
  StudentList *out;
} RecordWalk;

/**
 * @brief 主记录目录枚举回调。
 * @details 按 2-2-2-1-2 的分组逐层下探，最后一层加载主记录并追加到列表；形状
 *          不符的条目直接跳过，不视为错误。
 * @param[in] name 当前条目的名称。
 * @param[in] kind 当前条目的文件系统类型。
 * @param[in,out] context 当前层的遍历状态。
 * @return `APP_OK` 表示继续枚举；加载、分配或递归枚举失败时返回对应错误码。
 */
static AppResult visit_record(const char *name, const FileAccessKind kind,
                              void *context) {
  const RecordWalk *walk = context;
  // widths 与 offsets 描述 2-2-2-1-2 分组：第 d 层占 widths[d] 位，
  // 落在学号的 offsets[d] 位置。
  static const unsigned widths[] = {2, 2, 2, 1, 2};
  static const unsigned offsets[] = {0, 2, 4, 6, 7};
  const unsigned width = widths[walk->depth];
  const unsigned offset = offsets[walk->depth];
  char part[3] = {};
  if (walk->depth < 4) {
    // 前四层必须是名字恰好为 width 的数字目录，其余条目直接跳过。
    if (kind != FILE_ACCESS_DIRECTORY || !digits(name, width))
      return APP_OK;
  } else {
    // 最后一层是文件名「末两位数字 + .json」，共 7 个字符。
    if (kind != FILE_ACCESS_REGULAR || strlen(name) != 7 ||
        strcmp(name + 2, ".json") != 0)
      return APP_OK;
  }
  memcpy(part, name, width);
  if (!digits(part, width))
    return APP_OK;
    // 每层持有一份上下文副本，兄弟目录之间互不影响。
  RecordWalk next = *walk;
  // 把本层数字写入学号的对应位置并保持以 NUL 结尾，最后一层才能得到完整学号。
  memcpy(next.id + offset, part, width);
  next.id[offset + width] = '\0';
  if (walk->depth == 4) {
    StudentCardRecord record;
    AppResult r = storage_record_load(next.id, &record);
    if (r == APP_OK && !student_list_append(walk->out, &record))
      r = APP_ERR_NO_MEMORY;
    return r;
  }
  char *path = path_with_suffix(walk->path, name);
  if (!path)
    return APP_ERR_NO_MEMORY;
  next.path = path;
  next.depth++;
  const AppResult r = file_access_visit_directory(path, visit_record, &next);
  free(path);
  return r;
}

AppResult storage_record_list(StudentList *out) {
  if (!out || out->head || out->tail || out->size)
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  RecordWalk walk = {.path = students_dir, .depth = 0, .id = {}, .out = out};
  // 枚举中途失败时清空列表，调用方不会拿到不完整的结果。
  if (r == APP_OK)
    r = file_access_visit_directory(students_dir, visit_record, &walk);
  if (r != APP_OK)
    student_list_clear(out);
  return r;
}

typedef struct {
  const char *name;
  StudentList *out;
} NameQuery;
/**
 * @brief 姓名索引目录枚举回调。
 * @details 加载以学号命名的索引项对应的主记录，主记录缺失或姓名与查询不符时
 *          跳过。
 * @param[in] id 当前条目的名称，即学号。
 * @param[in] kind 当前条目的文件系统类型。
 * @param[in,out] context 姓名查询上下文。
 * @return `APP_OK` 表示继续枚举；加载失败或追加失败时返回对应错误码。
 */
static AppResult visit_name(const char *id, const FileAccessKind kind,
                            void *context) {
  if (kind != FILE_ACCESS_REGULAR || !digits(id, STUDENT_ID_LENGTH))
    return APP_OK;
  const NameQuery *q = context;
  StudentCardRecord record;
  const AppResult r = storage_record_load(id, &record);
  if (r == APP_ERR_NOT_FOUND)
    return APP_OK;
  if (r != APP_OK)
    return r;
  if (!strcmp(record.name, q->name) && !student_list_append(q->out, &record))
    return APP_ERR_NO_MEMORY;
  return APP_OK;
}

AppResult storage_record_find_by_name(const char *name, StudentList *out) {
  if (!out || out->head || out->tail || out->size ||
      !text_valid(name, NAME_MAX_BYTES, false))
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  if (r != APP_OK)
    return r;
  char *path = name_path(name);
  if (!path)
    return APP_ERR_NO_MEMORY;
  NameQuery query = {.name = name, .out = out};
  // 只把姓名目录本身缺失当作无命中，不吞掉回调中的存储错误。
  FileAccessKind kind;
  r = file_access_kind(path, &kind);
  if (r == APP_ERR_NOT_FOUND)
    r = APP_OK;
  else if (r == APP_OK)
    r = file_access_visit_directory(path, visit_name, &query);
  free(path);
  if (r != APP_OK)
    student_list_clear(out);
  return r;
}

AppResult storage_name_index_append(const char *name, const char *id) {
  if (!text_valid(name, NAME_MAX_BYTES, false) ||
      !digits(id, STUDENT_ID_LENGTH))
    return APP_ERR_INVALID_ARGUMENT;
  AppResult r = ready();
  if (r != APP_OK)
    return r;
  StudentCardRecord record;
  r = storage_record_load(id, &record);
  if (r != APP_OK)
    return r;
  if (strcmp(record.name, name) != 0)
    return APP_ERR_INVALID_ARGUMENT;
  char *dir = name_path(name);
  if (!dir)
    return APP_ERR_NO_MEMORY;
  r = file_access_make_directories(dir);
  char *path = path_with_suffix(dir, id);
  free(dir);
  if (!path)
    return APP_ERR_NO_MEMORY;
  // 索引项是空文件：不存在则创建，已存在则必须仍是空的普通文件。
  if (r == APP_OK) {
    FileAccessKind kind;
    r = file_access_kind(path, &kind);
    if (r == APP_ERR_NOT_FOUND)
      r = file_access_write(path, nullptr, 0);
    else if (r == APP_OK) {
      if (kind != FILE_ACCESS_REGULAR)
        r = APP_ERR_INVALID_DATA;
      else {
        char *data;
        size_t size;
        r = file_access_read(path, &data, &size);
        if (r == APP_OK) {
          free(data);
          // 非空内容说明索引项已被占用，不能当作已存在。
          if (size)
            r = APP_ERR_INVALID_DATA;
        }
      }
    }
  }
  free(path);
  return r;
}

typedef struct ActualIndexNode {
  char *path;
  char *dir;
  char id[STUDENT_ID_LENGTH + 1];
  struct ActualIndexNode *next;
} ActualIndexNode;

typedef struct MissingIndexNode {
  char id[STUDENT_ID_LENGTH + 1];
  char name[NAME_MAX_BYTES + 1];
  struct MissingIndexNode *next;
} MissingIndexNode;

typedef struct StaleIndexNode {
  char *path;
  struct StaleIndexNode *next;
} StaleIndexNode;

typedef struct {
  MissingIndexNode *missing_head;
  size_t missing_count;
  StaleIndexNode *stale_head;
  size_t stale_count;
} NameIndexAnalysis;

/**
 * @brief 释放分析结果中的两个链表。
 * @details 同时清零计数，可重复调用。
 * @param[in,out] analysis 待释放的分析结果。
 */
static void free_analysis(NameIndexAnalysis *analysis) {
  MissingIndexNode *m = analysis->missing_head;
  while (m) {
    MissingIndexNode *next = m->next;
    free(m);
    m = next;
  }
  StaleIndexNode *s = analysis->stale_head;
  while (s) {
    StaleIndexNode *next = s->next;
    free(s->path);
    free(s);
    s = next;
  }
  analysis->missing_head = nullptr;
  analysis->stale_head = nullptr;
  analysis->missing_count = 0;
  analysis->stale_count = 0;
}

typedef struct {
  const char *dir_path;
  ActualIndexNode **head;
} ActualCollector;

/**
 * @brief 递归枚举姓名索引目录，收集实际存在的索引项。
 * @details 只收集形状合规且内容为空的索引文件。
 * @param[in] name 当前条目的名称。
 * @param[in] kind 当前条目的文件系统类型。
 * @param[in,out] context 当前目录的收集状态。
 * @return `APP_OK` 表示继续枚举；读取或分配失败时返回对应错误码。
 */
static AppResult collect_actual_indexes(const char *name,
                                        const FileAccessKind kind,
                                        void *context) {
  const ActualCollector *col = context;
  if (kind == FILE_ACCESS_DIRECTORY) {
    // 逐级下探，每层用自己的目录路径，兄弟目录之间互不影响。
    char *sub = path_with_suffix(col->dir_path, name);
    if (!sub)
      return APP_ERR_NO_MEMORY;
    ActualCollector next_col = {.dir_path = sub, .head = col->head};
    const AppResult r =
        file_access_visit_directory(sub, collect_actual_indexes, &next_col);
    free(sub);
    return r;
  }
  // 只有位于形状合规的索引目录下、以学号命名且内容为空的文件才算索引项。
  if (kind == FILE_ACCESS_REGULAR && digits(name, STUDENT_ID_LENGTH) &&
      name_index_directory_valid(col->dir_path)) {
    char *path = path_with_suffix(col->dir_path, name);
    if (!path)
      return APP_ERR_NO_MEMORY;
    char *data = nullptr;
    size_t size = 0;
    const AppResult r = file_access_read(path, &data, &size);
    if (r != APP_OK) {
      free(path);
      return r;
    }
    file_access_free(data);
    // 读取只为确认文件为空；非空文件不是合法索引项，直接忽略。
    if (size == 0) {
      ActualIndexNode *node = malloc(sizeof(*node));
      if (!node) {
        free(path);
        return APP_ERR_NO_MEMORY;
      }
      node->path = path;
      node->dir = duplicate_string(col->dir_path);
      if (!node->dir) {
        free(path);
        free(node);
        return APP_ERR_NO_MEMORY;
      }
      memcpy(node->id, name, sizeof(node->id));
      node->next = *col->head;
      *col->head = node;
      return APP_OK;
    }
    free(path);
  }
  return APP_OK;
}

/**
 * @brief 比对全部主记录与实际存在的索引项。
 * @details 把缺项与过期项挂入 `analysis`；只读，不修改任何文件。已挂入的节点
 *          始终由调用方用 `free_analysis` 释放。
 * @param[in,out] analysis 接收缺项与过期项的分析结果。
 * @return `APP_OK` 表示分析完成；路径被占用或索引项非空返回
 *         `APP_ERR_INVALID_DATA`，其余错误按原结果传播。
 */
static AppResult analyze_name_indexes(NameIndexAnalysis *analysis) {
  AppResult r = ready();
  if (r != APP_OK)
    return r;

  // 先取全部主记录，再逐条推导它应有的索引路径。
  StudentList students = {};
  r = storage_record_list(&students);
  if (r != APP_OK)
    return r;

  for (const StudentNode *node = students.head; node; node = node->next) {
    const StudentCardRecord *rec = &node->value;
    char *dir = name_path(rec->name);
    if (!dir) {
      student_list_clear(&students);
      return APP_ERR_NO_MEMORY;
    }
    // 索引路径上的每一级都必须不存在或仍是目录；被非目录占用说明路径冲突。
    const size_t prefix_len = strlen(names_dir);
    for (size_t i = prefix_len + 1; dir[i]; i++) {
      if (dir[i] == '/') {
        dir[i] = '\0';
        FileAccessKind pk;
        const AppResult pr = file_access_kind(dir, &pk);
        dir[i] = '/';
        if (pr == APP_OK && pk != FILE_ACCESS_DIRECTORY) {
          free(dir);
          student_list_clear(&students);
          return APP_ERR_INVALID_DATA;
        }
      }
    }
    // 末级目录本身同理，被占用即按数据无效处理。
    FileAccessKind dk;
    const AppResult dr = file_access_kind(dir, &dk);
    if (dr == APP_OK && dk != FILE_ACCESS_DIRECTORY) {
      free(dir);
      student_list_clear(&students);
      return APP_ERR_INVALID_DATA;
    }

    char *file_path = path_with_suffix(dir, rec->student_id);
    free(dir);
    if (!file_path) {
      student_list_clear(&students);
      return APP_ERR_NO_MEMORY;
    }
    // 索引项文件不存在记为缺项；已存在则必须是空普通文件。
    FileAccessKind fk;
    const AppResult fr = file_access_kind(file_path, &fk);
    if (fr == APP_ERR_NOT_FOUND) {
      MissingIndexNode *m = malloc(sizeof(*m));
      if (!m) {
        free(file_path);
        student_list_clear(&students);
        return APP_ERR_NO_MEMORY;
      }
      memcpy(m->id, rec->student_id, sizeof(m->id));
      memcpy(m->name, rec->name, sizeof(m->name));
      m->next = analysis->missing_head;
      analysis->missing_head = m;
      analysis->missing_count++;
    } else if (fr == APP_OK) {
      if (fk != FILE_ACCESS_REGULAR) {
        free(file_path);
        student_list_clear(&students);
        return APP_ERR_INVALID_DATA;
      }
      char *data = nullptr;
      size_t size = 0;
      r = file_access_read(file_path, &data, &size);
      if (r != APP_OK) {
        free(file_path);
        student_list_clear(&students);
        return r;
      }
      file_access_free(data);
      if (size != 0) {
        free(file_path);
        student_list_clear(&students);
        return APP_ERR_INVALID_DATA;
      }
    } else {
      free(file_path);
      student_list_clear(&students);
      return fr;
    }
    free(file_path);
  }

  // 再从文件系统反向枚举实际存在的索引项。
  ActualIndexNode *actual_head = nullptr;
  ActualCollector col = {.dir_path = names_dir, .head = &actual_head};
  r = file_access_visit_directory(names_dir, collect_actual_indexes, &col);
  if (r != APP_OK && r != APP_ERR_NOT_FOUND) {
    while (actual_head) {
      ActualIndexNode *next = actual_head->next;
      free(actual_head->path);
      free(actual_head->dir);
      free(actual_head);
      actual_head = next;
    }
    student_list_clear(&students);
    return r;
  }

  // 主记录已不存在，或主记录仍在但姓名目录已不是同一个目录，都算过期。
  for (const ActualIndexNode *act = actual_head; act; act = act->next) {
    StudentCardRecord *s = student_list_find_by_id(&students, act->id);
    bool is_stale = false;
    if (!s) {
      is_stale = true;
    } else {
      char *expected_dir = name_path(s->name);
      if (!expected_dir) {
        while (actual_head) {
          ActualIndexNode *next = actual_head->next;
          free(actual_head->path);
          free(actual_head->dir);
          free(actual_head);
          actual_head = next;
        }
        student_list_clear(&students);
        return APP_ERR_NO_MEMORY;
      }
      bool same = false;
      const AppResult sr =
          file_access_same_directory(act->dir, expected_dir, &same);
      free(expected_dir);
      if (sr == APP_ERR_NOT_FOUND) {
        same = false;
      } else if (sr != APP_OK) {
        while (actual_head) {
          ActualIndexNode *next = actual_head->next;
          free(actual_head->path);
          free(actual_head->dir);
          free(actual_head);
          actual_head = next;
        }
        student_list_clear(&students);
        return sr;
      }
      if (!same)
        is_stale = true;
    }

    if (is_stale) {
      StaleIndexNode *st = malloc(sizeof(*st));
      if (!st) {
        while (actual_head) {
          ActualIndexNode *next = actual_head->next;
          free(actual_head->path);
          free(actual_head->dir);
          free(actual_head);
          actual_head = next;
        }
        student_list_clear(&students);
        return APP_ERR_NO_MEMORY;
      }
      st->path = duplicate_string(act->path);
      if (!st->path) {
        free(st);
        while (actual_head) {
          ActualIndexNode *next = actual_head->next;
          free(actual_head->path);
          free(actual_head->dir);
          free(actual_head);
          actual_head = next;
        }
        student_list_clear(&students);
        return APP_ERR_NO_MEMORY;
      }
      st->next = analysis->stale_head;
      analysis->stale_head = st;
      analysis->stale_count++;
    }
  }

  while (actual_head) {
    ActualIndexNode *next = actual_head->next;
    free(actual_head->path);
    free(actual_head->dir);
    free(actual_head);
    actual_head = next;
  }
  student_list_clear(&students);
  return APP_OK;
}

AppResult storage_name_index_check(NameIndexReport *out) {
  if (!out)
    return APP_ERR_INVALID_ARGUMENT;
  NameIndexAnalysis analysis = {};
  // 只在分析成功时写输出，失败时 *out 保持原值。
  const AppResult r = analyze_name_indexes(&analysis);
  if (r == APP_OK) {
    out->missing = analysis.missing_count;
    out->stale = analysis.stale_count;
  }
  free_analysis(&analysis);
  return r;
}

AppResult storage_name_index_repair() {
  NameIndexAnalysis analysis = {};
  AppResult r = analyze_name_indexes(&analysis);
  if (r != APP_OK) {
    free_analysis(&analysis);
    return r;
  }
  // 预检已通过：先补齐缺项，再删除过期空索引文件；已完成的修改不回滚。
  for (const MissingIndexNode *m = analysis.missing_head; m; m = m->next) {
    char *dir = name_path(m->name);
    if (!dir) {
      free_analysis(&analysis);
      return APP_ERR_NO_MEMORY;
    }
    r = file_access_make_directories(dir);
    char *path = path_with_suffix(dir, m->id);
    free(dir);
    if (!path) {
      free_analysis(&analysis);
      return APP_ERR_NO_MEMORY;
    }
    if (r == APP_OK)
      r = file_access_write(path, nullptr, 0);
    free(path);
    if (r != APP_OK) {
      free_analysis(&analysis);
      return r;
    }
  }
  for (const StaleIndexNode *s = analysis.stale_head; s; s = s->next) {
    r = file_access_remove(s->path);
    if (r != APP_OK) {
      free_analysis(&analysis);
      return r;
    }
  }
  free_analysis(&analysis);
  return APP_OK;
}
