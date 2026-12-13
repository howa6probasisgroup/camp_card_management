#include "cli.h"
#include "storage.h"

#include <stdio.h>
#include <stdlib.h>

/**
 * @brief 正式数据目录名。
 * @details 路径相对于启动工作目录；测试通过各自临时目录调用存储接口，入口
 *          只使用该目录。
 */
static constexpr char DATA_DIRECTORY[] = "data";

/**
 * @brief 运行正式程序入口。
 * @details 初始化存储、运行 CLI 并关闭存储；业务操作由 CLI 通过服务接口完成。
 * @return 全部步骤成功时返回 `EXIT_SUCCESS`，否则返回 `EXIT_FAILURE`。
 */
int main() {
  // 目录相对启动工作目录解析；初始化会创建账号、学生和姓名索引目录。
  AppResult result = storage_init(DATA_DIRECTORY);
  if (result != APP_OK) {
    // 初始化失败时存储层未保留资源，直接退出；提示不包含路径。
    fputs("无法初始化数据目录，程序退出。\n", stderr);
    return EXIT_FAILURE;
  }

  // CLI 只通过服务接口执行业务操作，自身不读写 JSON。
  result = cli_run();
  // 无论 CLI 结果如何都要释放进程内存储状态；关闭不会额外持久化数据。
  const AppResult shutdown_result = storage_shutdown();

  // 两类失败分别提示，CLI 失败优先于关闭失败。
  if (result != APP_OK) {
    fputs("程序运行失败，已退出。\n", stderr);
    return EXIT_FAILURE;
  }
  if (shutdown_result != APP_OK) {
    fputs("数据目录关闭失败。\n", stderr);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
