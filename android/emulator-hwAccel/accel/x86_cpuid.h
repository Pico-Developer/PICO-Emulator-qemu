#ifndef X86_CPUID_H
#define X86_CPUID_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * 在x86架构的处理器中，CPUID（CPU Identification）指令是一个非常有用的工具，
 * 它允许软件查询CPU的各种功能特性和制造商信息。对于Android系统或任何基于x86架构的操作系统而言，
 * 了解CPU的能力是非常关键的，因为它可以帮助系统更好地优化性能和资源管理。
 * android_get_x86_cpuid_function_max ，
 * 其目的是为了检索当前处理器所支持的CPUID指令的最大功能号。
 * CPUID指令通过其function参数来指定要查询的信息类型，
 * 而这个最大功能号则决定了可以查询哪些类型的信息。
 *
 * CPUID指令通常通过向EAX寄存器写入一个特定的值（即功能号）来触发，
 * 然后CPU会将结果写入EAX、EBX、ECX和EDX寄存器中。
 * 这些寄存器中包含了关于CPU的各种信息，如制造商ID、CPU型号、特性标志、缓存信息等。
 *
 * 不同的功能号对应不同的查询请求。例如：
 * 功能号0x00通常返回最高版本的CPUID指令支持情况，以及基本的CPU型号和制造商信息。
 * 功能号0x01返回CPU的详细版本信息、家族、型号、步进以及品牌标识符等。
 * 功能号0x80000000到0x80000008（或更高）通常用于查询AMD处理器的扩展信息。
 * 功能号0x7（对于Intel处理器）和其他特定功能号可能返回关于CPU的扩展特性信息，如缓存大小、线程数量等。
 *
 */
uint32_t android_get_x86_cpuid_function_max();

uint32_t android_get_x86_cpuid_extended_function_max();

/* The following list of CPUID features is based on Table 1 in section 'ABI
 * Management' of NDK Programmer's Guide (Android NDK r10c). */
/* Applicable when calling CPUID with EAX=1 */
#define CPUID_EDX_MMX      (1 << 23)
#define CPUID_EDX_SSE      (1 << 25)
#define CPUID_EDX_SSE2     (1 << 26)
#define CPUID_ECX_SSE3     (1 << 0)
#define CPUID_ECX_SSSE3    (1 << 9)
#define CPUID_ECX_SSE41    (1 << 19)
#define CPUID_ECX_SSE42    (1 << 20)
#define CPUID_ECX_POPCNT   (1 << 23)


/*
 * 检索主机CPU的x86 CPUID。
 *
 * 使用给定的参数在主机CPU上执行x86 CPUID指令，并将结果保存在给定的位置。在非x86主机上不执行任何操作。
 *
 */
void android_get_x86_cpuid(uint32_t function, uint32_t count,
                           uint32_t *eax, uint32_t *ebx,
                           uint32_t *ecx, uint32_t *edx);

/*
 * 以null结尾的字符串检索x86 CPUID供应商id
 * examples: "GenuineIntel" "AuthenticAMD" "VMwareVMware"
 * |vendor_id_len| - must be at least 13 bytes
 */
void android_get_x86_cpuid_vendor_id(char* vendor_id, size_t vendor_id_len);


/*
 * 获取当前运行的管理程序的供应商ID。如果没有虚拟机监控程序，则返回空字符串
 * examples: "VMWareVMWare" "KVMKVMKVM" "VBoxVBoxVBox", ""
 * |vendor_id| - an output buffer, is always null-terminated after the call
 * |vendor_id_len| - must be at least 13 bytes
 */
void android_get_x86_cpuid_vmhost_vendor_id(char* vendor_id,
                                            size_t vendor_id_len);

// Possible CPU vendor ID types
// Some VMs report their own CPU vendor ID instead of the real hardware,
// in that case VENDOR_ID_VM is used
typedef enum {
    VENDOR_ID_AMD,
    VENDOR_ID_INTEL,
    VENDOR_ID_VIA,
    VENDOR_ID_VM,
    VENDOR_ID_OTHER,
} CpuVendorIdType;

// Possible VM Vendor IDs
// Special values:
//   VENDOR_VM_NOTVM - not a VM, the string is known to identify a real CPU
//   VENDOR_VM_OTHER - have no idea of the meaning of the vendor ID string
typedef enum {
    VENDOR_VM_VMWARE = 0,
    VENDOR_VM_VBOX,
    VENDOR_VM_HYPERV,
    VENDOR_VM_KVM,
    VENDOR_VM_XEN,
    VENDOR_VM_NOTVM,
    VENDOR_VM_OTHER
} CpuVendorVmType;


// Returns the type of vendor ID
CpuVendorIdType android_get_x86_cpuid_vendor_id_type(const char* vendor_id);
CpuVendorVmType android_get_x86_cpuid_vendor_vmhost_type(const char* vendor_id);


/*如果CPU支持AMD64指令集，则返回true。
 *
 */
bool android_get_x86_cpuid_is_64bit_capable();

/*
 * 通过CPU供应商ID识别已知的VM供应商ID-不要与VMHost供应商ID混淆
 * 如果从cpuid检索到的|vendor_id|是四个已知VM主机供应商id字符串之一，则返回1。
 * 这只是另一种写作方式：bool res=android_get_x86_cpuid_vendor_id_type（vendor_id）==vendor_id_VM；
 */
bool android_get_x86_cpuid_vendor_id_is_vmhost(const char* vendor_id);

/*
 * 如果CPU支持Intel VM-x功能，则返回1，否则返回0
 */
bool android_get_x86_cpuid_vmx_support();

/*
 * 如果CPU支持AMD SVM功能，则返回1，否则返回0
 */
bool android_get_x86_cpuid_svm_support();

/*
 * 如果CPU支持Intel NX（不执行）功能，则返回1，否则返回0
 */
bool android_get_x86_cpuid_nx_support();

/*
 * 如果CPU在Hypervisor下运行，则返回1
 */
bool android_get_x86_cpuid_is_vcpu();

/*
 * 如果CPU在Hyper-V根分区内运行，则返回true
 */
bool android_get_x86_cpuid_hyperv_root();
#endif // X86_CPUID_H
