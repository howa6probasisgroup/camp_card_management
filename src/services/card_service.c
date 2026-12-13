#include "services/card_service.h"

#include "service_helpers.h"
#include "storage.h"

#include <stdint.h>
#include <string.h>

/**
 * @brief 校验调用者的角色。
 * @details 依次判空、校验账号模型、确认角色等于所需角色。权限判断先于业务
 *          规则，且不访问存储；角色取自登录后的会话快照，调用方不得伪造。
 * @param[in] actor 已登录的调用者会话。
 * @param[in] role 允许执行该操作的角色。
 * @return `APP_OK` 表示调用者角色匹配，否则返回对应错误码。
 */
static AppResult check_actor(const Account *actor, const UserRole role) {
  if (actor == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!service_account_is_valid(actor)) {
    return APP_ERR_INVALID_DATA;
  }
  if (actor->role != role) {
    return APP_ERR_PERMISSION_DENIED;
  }
  return APP_OK;
}

/**
 * @brief 由输入资料构造主记录。
 * @details 复制六个文本字段，余额固定为 0，状态固定为 `CARD_STATUS_ACTIVE`，
 *          调用方不能指定初始余额或状态。`input` 须已通过
 *          `service_profile_is_valid`，复制长度才不会超出字段容量。
 * @param[in] input 已通过校验的学生资料。
 * @return 按值返回的主记录副本，不涉及堆内存。
 */
static StudentCardRecord record_from_profile(const StudentProfileInput *input) {
  StudentCardRecord record = {0};
  service_copy_text(record.student_id, sizeof record.student_id,
                    input->student_id);
  service_copy_text(record.name, sizeof record.name, input->name);
  service_copy_text(record.sex, sizeof record.sex, input->sex);
  service_copy_text(record.department, sizeof record.department,
                    input->department);
  service_copy_text(record.class_name, sizeof record.class_name,
                    input->class_name);
  service_copy_text(record.phone, sizeof record.phone, input->phone);
  record.balance_cents = 0;
  record.status = CARD_STATUS_ACTIVE;
  return record;
}

/**
 * @brief 按调用者绑定的学号重新读取主记录。
 * @details 目标卡只由账号绑定的学号确定，不接受另外传入的学号；每次都从存储
 *          重新读取，不使用会话中的旧数据，避免基于过期的余额或状态做修改。
 * @param[in] actor 已登录的卡用户会话。
 * @param[out] record 成功时接收主记录；失败时保持调用方传入的原值。
 * @return `APP_OK` 表示读取成功；学号格式非法或记录与主键不符返回
 *         `APP_ERR_INVALID_DATA`，其余错误按原结果传播。
 */
static AppResult load_card_user_record(const Account *actor,
                                       StudentCardRecord *record) {
  // 卡用户账号没有合法学号属于数据损坏，不是权限问题。
  if (!service_student_id_is_valid(actor->student_id)) {
    return APP_ERR_INVALID_DATA;
  }
  const AppResult result = storage_record_load(actor->student_id, record);
  if (result != APP_OK) {
    return result;
  }
  // 存储层已校验模型和主键，这里在修改前再确认一次。
  if (!service_student_record_is_valid(record) ||
      strcmp(record->student_id, actor->student_id) != 0) {
    return APP_ERR_INVALID_DATA;
  }
  return APP_OK;
}

AppResult card_issue(const Account *actor, const StudentProfileInput *input) {
  AppResult result = check_actor(actor, ROLE_CARD_CLERK);
  if (result != APP_OK) {
    return result;
  }
  if (input == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!service_profile_is_valid(input)) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  // 先查重，避免为已开卡的学生重复写主记录。
  StudentCardRecord existing = {0};
  result = storage_record_load(input->student_id, &existing);
  if (result == APP_OK) {
    // 已有记录损坏或主键不符时报错；否则视为该学号已经开卡。
    if (!service_student_record_is_valid(&existing) ||
        strcmp(existing.student_id, input->student_id) != 0) {
      return APP_ERR_INVALID_DATA;
    }
    return APP_ERR_ALREADY_EXISTS;
  }
  if (result != APP_ERR_NOT_FOUND) {
    return result;
  }

  // 初始余额和状态由接口决定，不取自输入。
  const StudentCardRecord record = record_from_profile(input);
  result = storage_record_save(&record);
  if (result != APP_OK) {
    return result;
  }
  // 主记录已落盘；索引失败不回滚，直接返回索引步骤的错误。
  return storage_name_index_append(record.name, record.student_id);
}

AppResult card_get_by_id(const Account *actor, const char *student_id,
                         StudentCardRecord *out) {
  if (actor == nullptr || student_id == nullptr || out == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!service_account_is_valid(actor)) {
    return APP_ERR_INVALID_DATA;
  }
  if (actor->role != ROLE_CARD_USER && actor->role != ROLE_CARD_CLERK) {
    return APP_ERR_PERMISSION_DENIED;
  }
  // 卡用户会话中的学号决定其可查询范围，格式非法说明会话数据损坏。
  if (actor->role == ROLE_CARD_USER &&
      !service_student_id_is_valid(actor->student_id)) {
    return APP_ERR_INVALID_DATA;
  }
  if (!service_student_id_is_valid(student_id)) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 目标学号由调用方给出，必须在读存储之前确认它属于调用者本人。
  if (actor->role == ROLE_CARD_USER &&
      strcmp(actor->student_id, student_id) != 0) {
    return APP_ERR_PERMISSION_DENIED;
  }

  StudentCardRecord record = {0};
  const AppResult result = storage_record_load(student_id, &record);
  if (result != APP_OK) {
    return result;
  }
  // 存储层已校验模型和主键，写输出前再确认一次。
  if (!service_student_record_is_valid(&record) ||
      strcmp(record.student_id, student_id) != 0) {
    return APP_ERR_INVALID_DATA;
  }
  // 仅在全部检查通过后写输出，失败时 *out 保持原值。
  *out = record;
  return APP_OK;
}

AppResult card_find_by_name(const Account *actor, const char *name,
                            StudentList *out) {
  AppResult result = check_actor(actor, ROLE_CARD_CLERK);
  if (result != APP_OK) {
    return result;
  }
  if (name == nullptr || out == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  // 只接受空列表：非空列表的节点所有权无法确定。
  if (out->size != 0) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!service_name_is_valid(name)) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  result = storage_record_find_by_name(name, out);
  if (result != APP_OK) {
    // 失败时清空列表，节点在此释放，调用方不必再清理。
    student_list_clear(out);
    return result;
  }
  // 逐条复核：索引项只提供候选，主记录才是结果来源。
  for (const StudentNode *node = out->head; node != nullptr;
       node = node->next) {
    if (!service_student_record_is_valid(&node->value) ||
        strcmp(node->value.name, name) != 0) {
      student_list_clear(out);
      return APP_ERR_INVALID_DATA;
    }
  }
  return APP_OK;
}

AppResult card_update_own_phone(const Account *actor, const char *phone) {
  AppResult result = check_actor(actor, ROLE_CARD_USER);
  if (result != APP_OK) {
    return result;
  }
  if (phone == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!service_phone_is_valid(phone)) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  StudentCardRecord record = {0};
  result = load_card_user_record(actor, &record);
  if (result != APP_OK) {
    return result;
  }
  service_copy_text(record.phone, sizeof record.phone, phone);
  // 整条记录写回；存储层直接写入，不提供回滚。
  return storage_record_save(&record);
}

AppResult card_recharge(const Account *actor, const int64_t amount_cents,
                        int64_t *new_balance_cents) {
  AppResult result = check_actor(actor, ROLE_CARD_USER);
  if (result != APP_OK) {
    return result;
  }
  if (new_balance_cents == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (amount_cents <= 0) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  StudentCardRecord record = {0};
  result = load_card_user_record(actor, &record);
  if (result != APP_OK) {
    return result;
  }
  // 冻结卡禁止资金业务；该判断在读取主记录之后、任何写入之前。
  if (record.status == CARD_STATUS_FROZEN) {
    return APP_ERR_CARD_FROZEN;
  }
  // 用减法判断上界，避免先相加造成有符号溢出。
  if (amount_cents > INT64_MAX - record.balance_cents) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  // 通过全部检查后才修改副本并落盘。
  record.balance_cents += amount_cents;
  result = storage_record_save(&record);
  if (result == APP_OK) {
    // 只有保存成功才写输出余额。
    *new_balance_cents = record.balance_cents;
  }
  return result;
}

AppResult card_consume(const Account *actor, const int64_t amount_cents,
                       int64_t *new_balance_cents) {
  AppResult result = check_actor(actor, ROLE_CARD_USER);
  if (result != APP_OK) {
    return result;
  }
  if (new_balance_cents == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (amount_cents <= 0) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  StudentCardRecord record = {0};
  result = load_card_user_record(actor, &record);
  if (result != APP_OK) {
    return result;
  }
  // 冻结卡禁止资金业务；该判断在读取主记录之后、任何写入之前。
  if (record.status == CARD_STATUS_FROZEN) {
    return APP_ERR_CARD_FROZEN;
  }
  if (amount_cents > record.balance_cents) {
    return APP_ERR_INSUFFICIENT_BALANCE;
  }

  // 通过全部检查后才修改副本并落盘。
  record.balance_cents -= amount_cents;
  result = storage_record_save(&record);
  if (result == APP_OK) {
    // 只有保存成功才写输出余额。
    *new_balance_cents = record.balance_cents;
  }
  return result;
}

AppResult card_set_status(const Account *actor, const char *student_id,
                          const CardStatus status) {
  AppResult result = check_actor(actor, ROLE_CARD_CLERK);
  if (result != APP_OK) {
    return result;
  }
  if (student_id == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!service_student_id_is_valid(student_id) ||
      (status != CARD_STATUS_ACTIVE && status != CARD_STATUS_FROZEN)) {
    return APP_ERR_INVALID_ARGUMENT;
  }

  StudentCardRecord record = {0};
  result = storage_record_load(student_id, &record);
  if (result != APP_OK) {
    return result;
  }
  // 存储层已校验模型和主键，修改前再确认一次。
  if (!service_student_record_is_valid(&record) ||
      strcmp(record.student_id, student_id) != 0) {
    return APP_ERR_INVALID_DATA;
  }
  // 状态与当前相同时直接成功，不写文件，余额和其他字段保持不变。
  if (record.status == status) {
    return APP_OK;
  }

  record.status = status;
  // 整条记录写回；存储层直接写入，不提供回滚。
  return storage_record_save(&record);
}
