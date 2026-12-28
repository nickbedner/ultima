#include "compiler_driver.h"
#include "compiler_worker_live.h"
#include "compiler_worker_ipc.h"

int main(int argc, char** argv) {
#if defined(__linux__) || defined(_WIN32)
  if (argc > 1 && !strcmp(argv[1], "--worker-ipc"))
    return compiler_worker_ipc_run(argc, argv, compile_request);
#endif
  if (argc > 1 && !strcmp(argv[1], "--worker-live"))
    return compiler_worker_live_run(argc, argv, compile_request);
  if (argc > 1 && !strcmp(argv[1], "--worker-batch"))
    return compiler_worker_run(argc, argv, compile_request);
  return compile_request(argc, argv);
}
