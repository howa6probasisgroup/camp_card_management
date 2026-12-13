#ifndef CAMP_CARD_MODEL_VALIDATION_H
#define CAMP_CARD_MODEL_VALIDATION_H

#include "models.h"

#include <stddef.h>

/**
 * @brief 在有界范围内求字符串长度。
 * @details 最多读取 `maximum` + 1 个字节，超长输入不会扫描整段内存。`text` 为
 *          NULL 时返回 `maximum` + 1，调用方按超限处理。
 * @param[in] text 待求长度的 NUL 结尾字符串；允许为 NULL。
 * @param[in] maximum 允许的最大长度。
 * @return 字符串长度；超过 `maximum` 或 `text` 为 NULL 时返回 `maximum` + 1。
 */
size_t model_bounded_length(const char *text, size_t maximum);
/**
 * @brief 判断单个字节是否为 ASCII 数字。
 * @details 直接按 `char` 区间比较，不依赖区域设置；非 ASCII 字节（含取值为负的
 *          `char`）一律为 false。
 * @param[in] value 待判断的字节。
 * @return 位于 `0` 到 `9` 时返回 true，否则返回 false。
 */
bool model_is_ascii_digit(char value);
/**
 * @brief 判断字符串是否恰好由指定数量的 ASCII 数字组成。
 * @details 存储层按 2-2-2-1-2 分组校验目录名时需要可变长度，因此长度由调用方
 *          给出；学号校验传 `STUDENT_ID_LENGTH`。
 * @param[in] text 待判断的 NUL 结尾字符串；NULL 视为不合法。
 * @param[in] count 要求的字节数。
 * @return 长度恰好为 `count` 且全为 ASCII 数字时返回 true，否则返回 false。
 */
bool model_digits_are_valid(const char *text, size_t count);
/**
 * @brief 严格校验 UTF-8 文本。
 * @details 拒绝过长编码、代理项、超出 Unicode 上限的码点、截断序列和孤立的后续
 *          字节，避免非法字节进入 JSON 和文件名。
 * @param[in] text 待校验的文本；NULL 视为不合法。
 * @param[in] maximum 允许的最大字节数。
 * @param[in] allow_empty 是否允许空字符串。
 * @return 文本合法时返回 true，否则返回 false。
 */
bool model_text_is_valid(const char *text, size_t maximum, bool allow_empty);
/**
 * @brief 校验用户名的格式。
 * @details 长度为 1..`USERNAME_MAX_BYTES` 字节，只允许 ASCII 字母、数字、`_`、
 *          `-` 和 `.`，区分大小写。
 * @param[in] username 待校验的 NUL 结尾用户名；NULL 视为不合法。
 * @return true 表示格式合法；false 表示为 NULL、长度超限或含非法字符。
 */
bool model_username_is_valid(const char *username);
/**
 * @brief 校验明文密码的长度。
 * @details 长度为 `PASSWORD_MIN_BYTES`..`PASSWORD_MAX_BYTES` 字节，按字节计数，
 *          多字节 UTF-8 字符占用多个字节；不检查字符组成或强度。
 * @param[in] password 待校验的 NUL 结尾明文密码；NULL 视为不合法。
 * @return true 表示长度在允许范围内；false 表示为 NULL 或长度越界。
 */
bool model_password_is_valid(const char *password);
/**
 * @brief 校验电话号码的格式。
 * @details 长度不超过 `PHONE_MAX_BYTES` 字节，允许空字符串；字符只能是 ASCII
 *          数字、`+`、`-` 和空格。只校验字符集和长度，不校验位置或位数。
 * @param[in] phone 待校验的 NUL 结尾电话；NULL 视为不合法。
 * @return true 表示格式合法；false 表示为 NULL、超长或含非法字符。
 */
bool model_phone_is_valid(const char *phone);
/**
 * @brief 校验开卡输入的整体学生资料。
 * @details 按学号、姓名、性别、院系、班级、电话的顺序逐项判断，任一项不合法即
 *          返回 false。不访问存储。
 * @param[in] profile 待校验的学生资料输入；NULL 视为不合法。
 * @return true 表示全部字段合法；false 表示为 NULL 或任一字段不合法。
 */
bool model_profile_is_valid(const StudentProfileInput *profile);
/**
 * @brief 校验账号模型。
 * @details 依次检查用户名格式、盐和派生值的小写十六进制长度，以及角色与学号的
 *          对应关系：卡用户须有合法学号，管理员和业务员须为空字符串，其他角色
 *          取值一律非法。不校验密码与派生值是否匹配，也不检查学号对应的主记录
 *          是否存在。
 * @param[in] account 待校验的账号记录；NULL 视为不合法。
 * @return true 表示模型合法；false 表示为 NULL 或任一字段不合法。
 */
bool model_account_is_valid(const Account *account);
/**
 * @brief 校验学生校园卡主记录。
 * @details 余额必须非负，状态必须是 `CARD_STATUS_ACTIVE` 或
 *          `CARD_STATUS_FROZEN`，并按学号、姓名、性别、院系、班级、电话的顺序
 *          校验资料字段。
 * @param[in] record 待校验的主记录；NULL 视为不合法。
 * @return true 表示模型合法；false 表示为 NULL 或任一字段不合法。
 */
bool model_record_is_valid(const StudentCardRecord *record);

#endif // CAMP_CARD_MODEL_VALIDATION_H
