#ifndef CAMP_CARD_SERVICES_SERVICE_HELPERS_H
#define CAMP_CARD_SERVICES_SERVICE_HELPERS_H

#include "models.h"

#include <stddef.h>

/**
 * @brief 校验调用者的角色。
 * @details 依次判空、校验账号模型、确认角色等于所需角色。权限判断先于业务
 *          规则，且不访问存储；角色取自登录后的会话快照，调用方不得伪造。
 * @param[in] actor 已登录的调用者会话。
 * @param[in] role 允许执行该操作的角色。
 * @return `APP_OK` 表示调用者角色匹配；`actor` 为 NULL 返回
 *         `APP_ERR_INVALID_ARGUMENT`，账号模型不合法返回
 *         `APP_ERR_INVALID_DATA`，角色不符返回 `APP_ERR_PERMISSION_DENIED`。
 */
AppResult service_check_actor(const Account *actor, UserRole role);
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
