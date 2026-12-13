#include "services/account_service.h"

#include "../model_validation.h"
#include "password.h"
#include "service_helpers.h"
#include "storage.h"

#include <string.h>

/**
 * @brief 判断角色取值是否为已定义角色。
 * @details `role` 来自接口参数，可能超出枚举范围，必须显式判断后才能写入账号
 *          记录。
 * @param[in] role 待判断的角色值。
 * @return 是三个已定义角色之一时返回 true，否则返回 false。
 */
static bool role_is_valid(const UserRole role) {
  return role == ROLE_ADMIN || role == ROLE_CARD_USER ||
         role == ROLE_CARD_CLERK;
}

AppResult account_create(const Account *actor, const char *username,
                         const char *password, const UserRole role,
                         const char *student_id) {
  AppResult result = service_check_actor(actor, ROLE_ADMIN);
  if (result != APP_OK) {
    return result;
  }
  if (username == nullptr || password == nullptr || student_id == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!model_username_is_valid(username) ||
      !model_password_is_valid(password) || !role_is_valid(role)) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 卡用户必须绑定合法学号，管理员和业务员必须传空字符串，两者不能互换。
  if (role == ROLE_CARD_USER) {
    if (!model_digits_are_valid(student_id, STUDENT_ID_LENGTH)) {
      return APP_ERR_INVALID_ARGUMENT;
    }
  } else if (student_id[0] != '\0') {
    return APP_ERR_INVALID_ARGUMENT;
  }

  // 先查重再生成凭据，避免为已存在的用户名做无用的密码派生。
  Account existing = {0};
  result = storage_account_load(username, &existing);
  if (result == APP_OK) {
    // 已有记录损坏或主键不符时报错，不覆盖；否则视为用户名已被占用。
    if (!model_account_is_valid(&existing) ||
        strcmp(existing.username, username) != 0) {
      return APP_ERR_INVALID_DATA;
    }
    return APP_ERR_ALREADY_EXISTS;
  }
  if (result != APP_ERR_NOT_FOUND) {
    return result;
  }

  if (role == ROLE_CARD_USER) {
    // 卡用户账号必须指向已开卡的学生：只读核对主记录，不修改它。
    StudentCardRecord record = {0};
    result = storage_record_load(student_id, &record);
    if (result != APP_OK) {
      return result;
    }
    if (!model_record_is_valid(&record) ||
        strcmp(record.student_id, student_id) != 0) {
      return APP_ERR_INVALID_DATA;
    }
  }

  // 零初始化使未赋值的字段为空字符串，随后逐项填入用户名、学号和角色。
  Account account = {0};
  service_copy_text(account.username, sizeof account.username, username);
  service_copy_text(account.student_id, sizeof account.student_id, student_id);
  account.role = role;
  result = password_create(password, account.password_salt_hex,
                           account.password_hash_hex);
  if (result != APP_OK) {
    return result;
  }
  // 全部检查通过后才写文件；存储层直接写入，不提供回滚。
  return storage_account_save(&account);
}

AppResult account_get(const Account *actor, const char *username,
                      Account *out) {
  AppResult result = service_check_actor(actor, ROLE_ADMIN);
  if (result != APP_OK) {
    return result;
  }
  if (username == nullptr || out == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!model_username_is_valid(username)) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  Account account = {0};
  result = storage_account_load(username, &account);
  if (result != APP_OK) {
    return result;
  }
  // 存储层已校验模型；写输出前复核模型和主键，损坏数据不交给调用方。
  if (!model_account_is_valid(&account) ||
      strcmp(account.username, username) != 0) {
    return APP_ERR_INVALID_DATA;
  }
  // 仅在全部检查通过后写输出，失败时 *out 保持原值。
  *out = account;
  return APP_OK;
}

AppResult account_list(const Account *actor, AccountList *out) {
  AppResult result = service_check_actor(actor, ROLE_ADMIN);
  if (result != APP_OK) {
    return result;
  }
  if (out == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 只接受空列表：非空列表说明调用方未初始化或重复使用，节点所有权不清。
  if (out->size != 0) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  result = storage_account_list(out);
  if (result != APP_OK) {
    // 失败时清空列表，节点在此释放，调用方不必再清理。
    account_list_clear(out);
    return result;
  }
  // 存储层已校验模型，这里逐个复核，避免把未复核的账号交给调用方。
  for (const AccountNode *node = out->head; node != nullptr;
       node = node->next) {
    if (!model_account_is_valid(&node->value)) {
      account_list_clear(out);
      return APP_ERR_INVALID_DATA;
    }
  }
  return APP_OK;
}

AppResult account_delete(const Account *actor, const char *username) {
  const AppResult result = service_check_actor(actor, ROLE_ADMIN);
  if (result != APP_OK) {
    return result;
  }
  if (username == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!model_username_is_valid(username)) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 按字节比较用户名；管理员不能删除自己正在使用的账号，避免会话失去主体。
  if (strcmp(actor->username, username) == 0) {
    return APP_ERR_PERMISSION_DENIED;
  }

  // 存储层删除前会再次核对记录的用户名，不存在时返回 APP_ERR_NOT_FOUND。
  return storage_account_delete(username);
}
