#pragma once

#include <cstdint>
#include <vector>

#ifdef __cplusplus
extern "C" {
#endif

void android_init_qnn_rpc_onnx_pipe(void);

#ifdef __cplusplus
}

namespace android {
namespace emulation {

bool qnn_rpc_onnx_process_message(const std::vector<uint8_t>& request,
                                  std::vector<uint8_t>* reply);
bool qnn_rpc_onnx_process_message_for_context(uint64_t context_id,
                                              const std::vector<uint8_t>& request,
                                              std::vector<uint8_t>* reply);
bool qnn_rpc_onnx_save_context(uint64_t context_id, std::vector<uint8_t>* out);
bool qnn_rpc_onnx_load_context(uint64_t context_id, const std::vector<uint8_t>& in);
void qnn_rpc_onnx_destroy_context(uint64_t context_id);
}  // namespace emulation
}  // namespace android
#endif
