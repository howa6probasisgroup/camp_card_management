#include "service_helpers.h"

#include "../model_validation.h"

#include <string.h>

AppResult service_check_actor(const Account *actor, const UserRole role) {
  if (actor == nullptr) {
    return APP_ERR_INVALID_ARGUMENT;
  }
  if (!model_account_is_valid(actor)) {
    return APP_ERR_INVALID_DATA;
  }
  if (actor->role != role) {
    return APP_ERR_PERMISSION_DENIED;
  }
  return APP_OK;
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
