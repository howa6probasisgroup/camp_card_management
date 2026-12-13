#include "services/auth_service.h"

#include "../model_validation.h"
#include "password.h"
#include "service_helpers.h"
#include "storage.h"

#include <string.h>

AppResult auth_needs_bootstrap(bool *out_needed) {
  if (out_needed == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  size_t account_count = 0;
  const AppResult result = storage_account_count(&account_count);
  if (result != APP_OK) {
    return result;
  }
  // 只有统计成功才写输出，失败时调用方读到的仍是原值。
  *out_needed = account_count == 0;
  return APP_OK;
}

AppResult auth_login(const char *username, const char *password, Account *out) {
  if (username == nullptr || password == nullptr || out == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 格式非法与密码错误返回同一结果，避免调用方据此探测账号是否存在。
  if (!model_username_is_valid(username) ||
      !model_password_is_valid(password)) {
    return APP_ERR_AUTH_FAILED;
  }

  Account account = {0};
  AppResult result = storage_account_load(username, &account);
  if (result == APP_ERR_NOT_FOUND) {
    // 账号不存在与密码错误返回同一结果，调用方无法据此区分。
    return APP_ERR_AUTH_FAILED;
  }
  if (result != APP_OK) {
    return result;
  }
  // 存储层已按路径主键核对用户名，这里在把快照交给调用方前再确认一次。
  if (strcmp(account.username, username) != 0) {
    return APP_ERR_INVALID_DATA;
  }

  result = password_verify(password, account.password_salt_hex,
                           account.password_hash_hex);
  if (result != APP_OK) {
    return result;
  }
  // 存储层已校验模型；写入会话快照前再复核一次，损坏数据不进入会话。
  if (!model_account_is_valid(&account)) {
    return APP_ERR_INVALID_DATA;
  }

  // 全部检查通过后才写输出，失败时 *out 保持原值。
  *out = account;
  return APP_OK;
}

AppResult auth_bootstrap_admin(const char *username, const char *password) {
  if (username == nullptr || password == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 此处没有需要保护的既有账号，格式错误直接按参数无效返回。
  if (!model_username_is_valid(username) ||
      !model_password_is_valid(password)) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  size_t account_count = 0;
  AppResult result = storage_account_count(&account_count);
  if (result != APP_OK) {
    return result;
  }
  if (account_count != 0) {
    return APP_ERR_ALREADY_EXISTS;
  }

  // 数量为零时仍再查一次目标用户名，避免覆盖目录中残留的同名文件。
  Account existing = {0};
  result = storage_account_load(username, &existing);
  if (result == APP_OK) {
    // 已有记录损坏或主键不符时报错，不得当作空目录继续创建。
    if (!model_account_is_valid(&existing) ||
        strcmp(existing.username, username) != 0) {
      return APP_ERR_INVALID_DATA;
    }
    return APP_ERR_ALREADY_EXISTS;
  }
  if (result != APP_ERR_NOT_FOUND) {
    return result;
  }

  // 零初始化保证学号为空字符串，满足非卡用户账号的模型约束。
  Account account = {0};
  service_copy_text(account.username, sizeof account.username, username);
  account.role = ROLE_ADMIN;
  result = password_create(password, account.password_salt_hex,
                           account.password_hash_hex);
  if (result != APP_OK) {
    return result;
  }
  // 全部检查通过后才写文件；存储层直接写入，不提供回滚。
  return storage_account_save(&account);
}

AppResult auth_change_password(const Account *actor, const char *old_password,
                               const char *new_password) {
  if (actor == nullptr || old_password == nullptr || new_password == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 会话快照只用于确定用户名和角色；模型不合法说明会话数据不可信。
  if (!model_account_is_valid(actor)) {
    return APP_ERR_INVALID_DATA;
  }
  // 旧密码长度不合法与旧密码错误返回同一结果。
  if (!model_password_is_valid(old_password)) {
    return APP_ERR_AUTH_FAILED;
  }
  if (!model_password_is_valid(new_password)) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  // 不信任会话快照中的凭据：账号可能已被其他会话改过密码或已被删除，
  // 因此按会话用户名重新读取，再据实校验旧密码。
  Account account = {0};
  AppResult result = storage_account_load(actor->username, &account);
  if (result != APP_OK) {
    return result;
  }
  if (!model_account_is_valid(&account)) {
    return APP_ERR_INVALID_DATA;
  }

  result = password_verify(old_password, account.password_salt_hex,
                           account.password_hash_hex);
  if (result != APP_OK) {
    return result;
  }

  // 新凭据先写入局部缓冲区，生成失败时已读取的账号内容不受影响。
  char salt[PASSWORD_SALT_HEX_LENGTH + 1] = {0};
  char hash[PASSWORD_HASH_HEX_LENGTH + 1] = {0};
  result = password_create(new_password, salt, hash);
  if (result != APP_OK) {
    return result;
  }

  // 派生值只经由局部缓冲区进入账号副本，不写入日志或输出。
  service_copy_text(account.password_salt_hex, sizeof account.password_salt_hex,
                    salt);
  service_copy_text(account.password_hash_hex, sizeof account.password_hash_hex,
                    hash);
  // 保存整条账号记录；存储层直接写入，不提供回滚。
  return storage_account_save(&account);
}
