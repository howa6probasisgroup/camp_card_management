#ifndef CAMP_CARD_SERVICES_SERVICE_HELPERS_H
#define CAMP_CARD_SERVICES_SERVICE_HELPERS_H

#include "models.h"

#include <stddef.h>

/**
 * @brief 校验用户名的格式。
 * @details 长度为 1..`USERNAME_MAX_BYTES` 字节，只允许 ASCII 字母、数字、`_`、
 *          `-` 和 `.`，区分大小写。`username` 为 NULL 时返回 false。
 *          只读参数，不访问存储。
 * @param[in] username 待校验的 NUL 结尾用户名；NULL 视为不合法。
 * @return true 表示格式合法；false 表示为 NULL、长度超限或含非法字符。
 */
bool service_username_is_valid(const char *username);
/**
 * @brief 校验明文密码的长度。
 * @details 长度为 `PASSWORD_MIN_BYTES`..`PASSWORD_MAX_BYTES` 字节，按字节计数，
 *          多字节 UTF-8 字符占用多个字节；不检查字符组成或强度。
 *          `password` 为 NULL 时返回 false。只读密码内容，不复制也不保存明文。
 * @param[in] password 待校验的 NUL 结尾明文密码；NULL 视为不合法。
 * @return true 表示长度在允许范围内；false 表示为 NULL 或长度越界。
 */
bool service_password_is_valid(const char *password);
/**
 * @brief 校验学号的格式。
 * @details 必须恰好是 `STUDENT_ID_LENGTH` 个 ASCII 数字，允许前导零。学号同时
 *          是卡号和主记录路径主键。`student_id` 为 NULL 时返回 false。
 * @param[in] student_id 待校验的 NUL 结尾学号；NULL 视为不合法。
 * @return true 表示格式合法；false 表示为 NULL、长度不符或含非数字字符。
 */
bool service_student_id_is_valid(const char *student_id);
/**
 * @brief 校验姓名的格式。
 * @details 必须是非空、不超过 `NAME_MAX_BYTES` 字节的严格 UTF-8 文本，按原始
 *          字节匹配，不做空白裁剪或规范化。调用方须保证 `name` 非 NULL，
 *          本函数不判空。
 * @param[in] name 待校验的 NUL 结尾姓名；须非 NULL。
 * @return true 表示格式合法；false 表示为空、超长或不是合法 UTF-8。
 */
bool service_name_is_valid(const char *name);
/**
 * @brief 校验电话号码的格式。
 * @details 长度不超过 `PHONE_MAX_BYTES` 字节，允许空字符串；字符只能是 ASCII
 *          数字、`+`、`-` 和空格。只校验字符集和长度，不校验位置或位数。
 *          `phone` 为 NULL 时返回 false。
 * @param[in] phone 待校验的 NUL 结尾电话；NULL 视为不合法。
 * @return true 表示格式合法；false 表示为 NULL、超长或含非法字符。
 */
bool service_phone_is_valid(const char *phone);
/**
 * @brief 校验开卡输入的整体学生资料。
 * @details `profile` 为 NULL 时返回 false；否则按学号、姓名、性别、院系、班级、
 *          电话的顺序逐项判断，任一项不合法即返回 false。不访问存储。
 * @param[in] profile 待校验的学生资料输入；NULL 视为不合法。
 * @return true 表示全部字段合法；false 表示为 NULL 或任一字段不合法。
 */
bool service_profile_is_valid(const StudentProfileInput *profile);
/**
 * @brief 校验账号模型。
 * @details 依次检查用户名格式、盐和派生值的小写十六进制长度，以及角色与学号的
 *          对应关系：卡用户须有合法学号，管理员和业务员须为空字符串，其他角色
 *          取值一律非法。不校验密码与派生值是否匹配，也不检查学号对应的主记录
 *          是否存在。`account` 为 NULL 时返回 false。
 * @param[in] account 待校验的账号记录；NULL 视为不合法。
 * @return true 表示模型合法；false 表示为 NULL 或任一字段不合法。
 */
bool service_account_is_valid(const Account *account);
/**
 * @brief 校验学生校园卡主记录。
 * @details 余额必须非负，状态必须是 `CARD_STATUS_ACTIVE` 或
 *          `CARD_STATUS_FROZEN`，并按学号、姓名、性别、院系、班级、电话的顺序
 *          校验资料字段。`record` 为 NULL 时返回 false。
 * @param[in] record 待校验的主记录；NULL 视为不合法。
 * @return true 表示模型合法；false 表示为 NULL 或任一字段不合法。
 */
bool service_student_record_is_valid(const StudentCardRecord *record);
/**
 * @brief 把文本连同末尾 NUL 复制到定容缓冲区。
 * @details `source` 须为非 NULL 的 NUL 结尾字符串，`destination` 须至少可写
 *          `capacity` 字节。容量不足以容纳末尾 NUL（含 `capacity` 为 0）时整体
 *          不写入，`destination` 保持原值，不做截断。调用方在调用前已校验文本
 *          长度，该分支只起防御作用。
 * @param[out] destination 接收副本的缓冲区；容量不足时保持原值。
 * @param[in] capacity `destination` 的字节容量，含末尾 NUL。
 * @param[in] source 待复制的 NUL 结尾文本；须非 NULL。
 */
void service_copy_text(char *destination, size_t capacity, const char *source);

#endif // CAMP_CARD_SERVICES_SERVICE_HELPERS_H
