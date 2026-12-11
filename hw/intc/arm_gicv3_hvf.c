/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ARM Generic Interrupt Controller using HVF platform support
 *
 * Copyright (c) 2025-2026 Mohamed Mediouni
 * Based on vGICv3 KVM code by Pavel Fedin
 *
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/intc/arm_gicv3_common.h"
#include "qemu/error-report.h"
#include "qemu/module.h"
#include "migration/vmstate.h"
#include "sysemu/hvf.h"
#include "gicv3_internal.h"
#include "vgic_common.h"
#include "qom/cpu.h"

#if !HVF_HAVE_VGIC
const VMStateDescription vmstate_gicv3_hvf = {
    .name = "arm_gicv3/hvf_gic_state",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (VMStateField[]) {
        VMSTATE_END_OF_LIST()
    },
};
#else
#include <Hypervisor/Hypervisor.h>
#include <os/object.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability"

typedef struct HVFARMGICv3Class {
    ARMGICv3CommonClass parent_class;
    DeviceRealize parent_realize;
    void (*parent_reset)(DeviceState *dev);
} HVFARMGICv3Class;

typedef struct HVFGICv3State {
    GICv3State gicv3_state;
    uint32_t size;
    void *state;
} HVFGICv3State;

#define HVF_GICV3(obj) OBJECT_CHECK(HVFGICv3State, (obj), TYPE_HVF_GICV3)
#define HVF_GICV3_CLASS(klass) \
    OBJECT_CLASS_CHECK(HVFARMGICv3Class, (klass), TYPE_HVF_GICV3)
#define HVF_GICV3_GET_CLASS(obj) \
    OBJECT_GET_CLASS(HVFARMGICv3Class, (obj), TYPE_HVF_GICV3)

/*
 * Loop through each distributor IRQ related register; since bits
 * corresponding to SPIs and PPIs are RAZ/WI when affinity routing
 * is enabled, we skip those.
 */
#define for_each_dist_irq_reg(_irq, _max, _field_width) \
    for (_irq = GIC_INTERNAL; _irq < _max; _irq += (32 / _field_width))

/*
 * Wrap calls to the vGIC APIs to assert_hvf_ok()
 * as a macro to keep the code clean.
 */
#define hvf_gic_get_distributor_reg(offset, reg) \
    assert_hvf_ok(hv_gic_get_distributor_reg(offset, reg))

#define hvf_gic_set_distributor_reg(offset, reg) \
    assert_hvf_ok(hv_gic_set_distributor_reg(offset, reg))

#define hvf_gic_get_redistributor_reg(vcpu, reg, value) \
    assert_hvf_ok(hv_gic_get_redistributor_reg(vcpu, reg, value))

#define hvf_gic_set_redistributor_reg(vcpu, reg, value) \
    assert_hvf_ok(hv_gic_set_redistributor_reg(vcpu, reg, value))

#define hvf_gic_get_icc_reg(vcpu, reg, value) \
    assert_hvf_ok(hv_gic_get_icc_reg(vcpu, reg, value))

#define hvf_gic_set_icc_reg(vcpu, reg, value) \
    assert_hvf_ok(hv_gic_set_icc_reg(vcpu, reg, value))

#define hvf_gic_get_ich_reg(vcpu, reg, value) \
    assert_hvf_ok(hv_gic_get_ich_reg(vcpu, reg, value))

#define hvf_gic_set_ich_reg(vcpu, reg, value) \
    assert_hvf_ok(hv_gic_set_ich_reg(vcpu, reg, value))

static void hvf_dist_get_priority(GICv3State *s, hv_gic_distributor_reg_t offset,
                                  uint8_t *bmp)
{
    uint64_t reg;
    uint32_t *field;
    int irq;

    field = (uint32_t *)bmp;

    for_each_dist_irq_reg(irq, s->num_irq, 8) {
        hvf_gic_get_distributor_reg(offset, &reg);
        *field = reg;
        offset += 4;
        field++;
    }
}

static void hvf_dist_put_priority(GICv3State *s, hv_gic_distributor_reg_t offset,
                                  uint8_t *bmp)
{
    uint32_t reg, *field;
    int irq;

    field = (uint32_t *)bmp;

    for_each_dist_irq_reg(irq, s->num_irq, 8) {
        reg = *field;
        hvf_gic_set_distributor_reg(offset, reg);
        offset += 4;
        field++;
    }
}

static void hvf_dist_get_edge_trigger(GICv3State *s,
                                      hv_gic_distributor_reg_t offset,
                                      uint32_t *bmp)
{
    uint64_t reg;
    int irq;

    for_each_dist_irq_reg(irq, s->num_irq, 2) {
        hvf_gic_get_distributor_reg(offset, &reg);
        reg = half_unshuffle32(reg >> 1);
        if (irq % 32 != 0) {
            reg = (reg << 16);
        }
        *gic_bmp_ptr32(bmp, irq) |= reg;
        offset += 4;
    }
}

static void hvf_dist_put_edge_trigger(GICv3State *s,
                                      hv_gic_distributor_reg_t offset,
                                      uint32_t *bmp)
{
    uint32_t reg;
    int irq;

    for_each_dist_irq_reg(irq, s->num_irq, 2) {
        reg = *gic_bmp_ptr32(bmp, irq);
        if (irq % 32 != 0) {
            reg = (reg & 0xffff0000) >> 16;
        } else {
            reg = reg & 0xffff;
        }
        reg = half_shuffle32(reg) << 1;
        hvf_gic_set_distributor_reg(offset, reg);
        offset += 4;
    }
}

static void hvf_dist_getbmp(GICv3State *s, hv_gic_distributor_reg_t offset,
                            uint32_t *bmp)
{
    uint64_t reg;
    int irq;

    for_each_dist_irq_reg(irq, s->num_irq, 1) {
        hvf_gic_get_distributor_reg(offset, &reg);
        *gic_bmp_ptr32(bmp, irq) = reg;
        offset += 4;
    }
}

static void hvf_dist_putbmp(GICv3State *s, hv_gic_distributor_reg_t offset,
                            hv_gic_distributor_reg_t clroffset, uint32_t *bmp)
{
    uint32_t reg;
    int irq;

    for_each_dist_irq_reg(irq, s->num_irq, 1) {
        if (clroffset != 0) {
            reg = 0;
            hvf_gic_set_distributor_reg(clroffset, reg);
            clroffset += 4;
        }
        reg = *gic_bmp_ptr32(bmp, irq);
        hvf_gic_set_distributor_reg(offset, reg);
        offset += 4;
    }
}

static void hvf_gicv3_check(GICv3State *s)
{
    uint64_t reg;
    uint32_t num_irq;

    hvf_gic_get_distributor_reg(HV_GIC_DISTRIBUTOR_REG_GICD_TYPER, &reg);
    num_irq = ((reg & 0x1f) + 1) * 32;

    if (num_irq < s->num_irq) {
        error_report("Model requests %u IRQs, but HVF supports max %u",
                     s->num_irq, num_irq);
        abort();
    }
}

static void hvf_gicv3_put_cpu_el2(CPUState *cpu_state, run_on_cpu_data arg)
{
    int num_pri_bits;
    GICv3CPUState *c = arg.host_ptr;
    hv_vcpu_t vcpu = c->cpu->hvf_fd;

    hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_VMCR_EL2, c->ich_vmcr_el2);
    hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_HCR_EL2, c->ich_hcr_el2);

    for (int i = 0; i < GICV3_LR_MAX; i++) {
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_LR0_EL2 + i,
                            c->ich_lr_el2[i]);
    }

    num_pri_bits = c->vpribits;

    switch (num_pri_bits) {
    case 7:
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2 + 3,
                            c->ich_apr[GICV3_G0][3]);
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2 + 2,
                            c->ich_apr[GICV3_G0][2]);
    case 6:
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2 + 1,
                            c->ich_apr[GICV3_G0][1]);
    default:
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2,
                            c->ich_apr[GICV3_G0][0]);
    }

    switch (num_pri_bits) {
    case 7:
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2 + 3,
                            c->ich_apr[GICV3_G1NS][3]);
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2 + 2,
                            c->ich_apr[GICV3_G1NS][2]);
    case 6:
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2 + 1,
                            c->ich_apr[GICV3_G1NS][1]);
    default:
        hvf_gic_set_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2,
                            c->ich_apr[GICV3_G1NS][0]);
    }
}

static void hvf_gicv3_put_cpu(CPUState *cpu_state, run_on_cpu_data arg)
{
    uint32_t reg;
    uint64_t reg64;
    int i, num_pri_bits;
    GICv3CPUState *c = arg.host_ptr;
    hv_vcpu_t vcpu = c->cpu->hvf_fd;

    reg = c->gicr_igroupr0;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_IGROUPR0,
                                  reg);

    reg = ~0;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ICENABLER0,
                                  reg);
    reg = c->gicr_ienabler0;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ISENABLER0,
                                  reg);

    reg = half_shuffle32(c->edge_trigger >> 16) << 1;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ICFGR1,
                                  reg);

    reg = ~0;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ICPENDR0,
                                  reg);
    reg = c->gicr_ipendr0;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ISPENDR0,
                                  reg);

    reg = ~0;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ICACTIVER0,
                                  reg);
    reg = c->gicr_iactiver0;
    hvf_gic_set_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ISACTIVER0,
                                  reg);

    for (i = 0; i < GIC_INTERNAL; i += 4) {
        reg = c->gicr_ipriorityr[i] |
              (c->gicr_ipriorityr[i + 1] << 8) |
              (c->gicr_ipriorityr[i + 2] << 16) |
              (c->gicr_ipriorityr[i + 3] << 24);
        hvf_gic_set_redistributor_reg(
            vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_IPRIORITYR0 + i, reg);
    }

    hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_SRE_EL1, c->icc_sre_el1);

    hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_CTLR_EL1,
                        c->icc_ctlr_el1[GICV3_NS]);
    hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_IGRPEN0_EL1,
                        c->icc_igrpen[GICV3_G0]);
    hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_IGRPEN1_EL1,
                        c->icc_igrpen[GICV3_G1NS]);
    hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_PMR_EL1, c->icc_pmr_el1);
    hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_BPR0_EL1, c->icc_bpr[GICV3_G0]);
    hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_BPR1_EL1, c->icc_bpr[GICV3_G1NS]);

    num_pri_bits =
        ((c->icc_ctlr_el1[GICV3_NS] & ICC_CTLR_EL1_PRIBITS_MASK) >>
         ICC_CTLR_EL1_PRIBITS_SHIFT) +
        1;

    switch (num_pri_bits) {
    case 7:
        reg64 = c->icc_apr[GICV3_G0][3];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1 + 3, reg64);
        reg64 = c->icc_apr[GICV3_G0][2];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1 + 2, reg64);
    case 6:
        reg64 = c->icc_apr[GICV3_G0][1];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1 + 1, reg64);
    default:
        reg64 = c->icc_apr[GICV3_G0][0];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1, reg64);
    }

    switch (num_pri_bits) {
    case 7:
        reg64 = c->icc_apr[GICV3_G1NS][3];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1 + 3, reg64);
        reg64 = c->icc_apr[GICV3_G1NS][2];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1 + 2, reg64);
    case 6:
        reg64 = c->icc_apr[GICV3_G1NS][1];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1 + 1, reg64);
    default:
        reg64 = c->icc_apr[GICV3_G1NS][0];
        hvf_gic_set_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1, reg64);
    }

    if (hvf_nested_virt_enabled()) {
        hvf_gicv3_put_cpu_el2(cpu_state, arg);
    }
}

static void hvf_gicv3_put(GICv3State *s)
{
    uint32_t reg;
    int ncpu, i;

    hvf_gicv3_check(s);

    reg = s->gicd_ctlr;
    hvf_gic_set_distributor_reg(HV_GIC_DISTRIBUTOR_REG_GICD_CTLR, reg);

    for (ncpu = 0; ncpu < s->num_cpu; ncpu++) {
        run_on_cpu_data data;
        data.host_ptr = &s->cpu[ncpu];
        run_on_cpu(s->cpu[ncpu].cpu, hvf_gicv3_put_cpu, data);
    }

    hvf_dist_putbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_ISENABLER0,
                    HV_GIC_DISTRIBUTOR_REG_GICD_ICENABLER0, s->enabled);

    hvf_dist_putbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_IGROUPR0, 0, s->group);

    for (i = GIC_INTERNAL; i < s->num_irq; i++) {
        uint32_t offset = HV_GIC_DISTRIBUTOR_REG_GICD_IROUTER32 + (8 * i) -
                          (8 * GIC_INTERNAL);
        hvf_gic_set_distributor_reg(offset, s->gicd_irouter[i]);
    }

    hvf_dist_put_edge_trigger(s, HV_GIC_DISTRIBUTOR_REG_GICD_ICFGR0,
                              s->edge_trigger);

    hvf_dist_putbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_ISPENDR0,
                    HV_GIC_DISTRIBUTOR_REG_GICD_ICPENDR0, s->pending);

    hvf_dist_putbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_ISACTIVER0,
                    HV_GIC_DISTRIBUTOR_REG_GICD_ICACTIVER0, s->active);

    hvf_dist_put_priority(s, HV_GIC_DISTRIBUTOR_REG_GICD_IPRIORITYR0,
                          s->gicd_ipriority);
}

static void hvf_gicv3_get_cpu_el2(CPUState *cpu_state, run_on_cpu_data arg)
{
    int num_pri_bits;
    GICv3CPUState *c = arg.host_ptr;
    hv_vcpu_t vcpu = c->cpu->hvf_fd;

    hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_VMCR_EL2, &c->ich_vmcr_el2);
    hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_HCR_EL2, &c->ich_hcr_el2);

    for (int i = 0; i < GICV3_LR_MAX; i++) {
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_LR0_EL2 + i,
                            &c->ich_lr_el2[i]);
    }

    num_pri_bits = c->vpribits;

    switch (num_pri_bits) {
    case 7:
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2 + 3,
                            &c->ich_apr[GICV3_G0][3]);
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2 + 2,
                            &c->ich_apr[GICV3_G0][2]);
    case 6:
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2 + 1,
                            &c->ich_apr[GICV3_G0][1]);
    default:
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP0R0_EL2,
                            &c->ich_apr[GICV3_G0][0]);
    }

    switch (num_pri_bits) {
    case 7:
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2 + 3,
                            &c->ich_apr[GICV3_G1NS][3]);
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2 + 2,
                            &c->ich_apr[GICV3_G1NS][2]);
    case 6:
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2 + 1,
                            &c->ich_apr[GICV3_G1NS][1]);
    default:
        hvf_gic_get_ich_reg(vcpu, HV_GIC_ICH_REG_AP1R0_EL2,
                            &c->ich_apr[GICV3_G1NS][0]);
    }
}

static void hvf_gicv3_get_cpu(CPUState *cpu_state, run_on_cpu_data arg)
{
    uint64_t reg;
    int i, num_pri_bits;
    GICv3CPUState *c = arg.host_ptr;
    hv_vcpu_t vcpu = c->cpu->hvf_fd;

    hvf_gic_get_redistributor_reg(
        vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_IGROUPR0, &reg);
    c->gicr_igroupr0 = reg;

    hvf_gic_get_redistributor_reg(
        vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ISENABLER0, &reg);
    c->gicr_ienabler0 = reg;

    hvf_gic_get_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ICFGR1,
                                  &reg);
    c->edge_trigger = half_unshuffle32(reg >> 1) << 16;

    hvf_gic_get_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ISPENDR0,
                                  &reg);
    c->gicr_ipendr0 = reg;

    hvf_gic_get_redistributor_reg(vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_ISACTIVER0,
                                  &reg);
    c->gicr_iactiver0 = reg;

    for (i = 0; i < GIC_INTERNAL; i += 4) {
        hvf_gic_get_redistributor_reg(
            vcpu, HV_GIC_REDISTRIBUTOR_REG_GICR_IPRIORITYR0 + i, &reg);
        c->gicr_ipriorityr[i] = extract32(reg, 0, 8);
        c->gicr_ipriorityr[i + 1] = extract32(reg, 8, 8);
        c->gicr_ipriorityr[i + 2] = extract32(reg, 16, 8);
        c->gicr_ipriorityr[i + 3] = extract32(reg, 24, 8);
    }

    hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_SRE_EL1, &c->icc_sre_el1);

    hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_CTLR_EL1,
                        &c->icc_ctlr_el1[GICV3_NS]);
    hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_IGRPEN0_EL1,
                        &c->icc_igrpen[GICV3_G0]);
    hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_IGRPEN1_EL1,
                        &c->icc_igrpen[GICV3_G1NS]);
    hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_PMR_EL1, &c->icc_pmr_el1);
    hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_BPR0_EL1,
                        &c->icc_bpr[GICV3_G0]);
    hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_BPR1_EL1,
                        &c->icc_bpr[GICV3_G1NS]);

    num_pri_bits =
        ((c->icc_ctlr_el1[GICV3_NS] & ICC_CTLR_EL1_PRIBITS_MASK) >>
         ICC_CTLR_EL1_PRIBITS_SHIFT) +
        1;

    switch (num_pri_bits) {
    case 7:
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1 + 3,
                            &c->icc_apr[GICV3_G0][3]);
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1 + 2,
                            &c->icc_apr[GICV3_G0][2]);
    case 6:
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1 + 1,
                            &c->icc_apr[GICV3_G0][1]);
    default:
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP0R0_EL1,
                            &c->icc_apr[GICV3_G0][0]);
    }

    switch (num_pri_bits) {
    case 7:
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1 + 3,
                            &c->icc_apr[GICV3_G1NS][3]);
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1 + 2,
                            &c->icc_apr[GICV3_G1NS][2]);
    case 6:
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1 + 1,
                            &c->icc_apr[GICV3_G1NS][1]);
    default:
        hvf_gic_get_icc_reg(vcpu, HV_GIC_ICC_REG_AP1R0_EL1,
                            &c->icc_apr[GICV3_G1NS][0]);
    }

    if (hvf_nested_virt_enabled()) {
        hvf_gicv3_get_cpu_el2(cpu_state, arg);
    }
}

static void hvf_gicv3_get(GICv3State *s)
{
    uint64_t reg;
    int ncpu, i;

    hvf_gicv3_check(s);

    hvf_gic_get_distributor_reg(HV_GIC_DISTRIBUTOR_REG_GICD_CTLR, &reg);
    s->gicd_ctlr = reg;

    for (ncpu = 0; ncpu < s->num_cpu; ncpu++) {
        run_on_cpu_data data;
        data.host_ptr = &s->cpu[ncpu];
        run_on_cpu(s->cpu[ncpu].cpu, hvf_gicv3_get_cpu, data);
    }

    hvf_dist_getbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_IGROUPR0, s->group);
    hvf_dist_getbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_ISENABLER0, s->enabled);
    hvf_dist_getbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_ISPENDR0, s->pending);
    hvf_dist_getbmp(s, HV_GIC_DISTRIBUTOR_REG_GICD_ISACTIVER0, s->active);
    hvf_dist_get_edge_trigger(s, HV_GIC_DISTRIBUTOR_REG_GICD_ICFGR0,
                              s->edge_trigger);
    hvf_dist_get_priority(s, HV_GIC_DISTRIBUTOR_REG_GICD_IPRIORITYR0,
                          s->gicd_ipriority);

    for (i = GIC_INTERNAL; i < s->num_irq; i++) {
        uint32_t offset = HV_GIC_DISTRIBUTOR_REG_GICD_IROUTER32 + (8 * i) -
                          (8 * GIC_INTERNAL);
        hvf_gic_get_distributor_reg(offset, &s->gicd_irouter[i]);
    }
}

static void hvf_gicv3_set_irq(void *opaque, int irq, int level)
{
    GICv3State *s = opaque;

    if (irq < (s->num_irq - GIC_INTERNAL)) {
        assert_hvf_ok(hv_gic_set_spi(GIC_INTERNAL + irq, !!level));
    }
}

static void hvf_gicv3_realize(DeviceState *dev, Error **errp)
{
    HVFGICv3State *hs = HVF_GICV3(dev);
    GICv3State *s = &hs->gicv3_state;
    HVFARMGICv3Class *kgc = HVF_GICV3_GET_CLASS(hs);

    kgc->parent_realize(dev, errp);
    if (*errp) {
        return;
    }

    if (s->revision != 3) {
        error_setg(errp, "unsupported GIC revision %d for platform GIC",
                   s->revision);
        return;
    }

    if (s->security_extn) {
        error_setg(errp, "the platform vGICv3 does not implement the "
                         "security extensions");
        return;
    }

    gicv3_init_irqs_and_mmio(s, hvf_gicv3_set_irq, NULL);

}

static void hvf_gicv3_reset(DeviceState *dev)
{
    HVFGICv3State *hs = HVF_GICV3(dev);
    HVFARMGICv3Class *kgc = HVF_GICV3_GET_CLASS(hs);

    if (kgc->parent_reset) {
        kgc->parent_reset(dev);
    }

    /*
     * The HVF GIC is not reset by the QEMU model reset above. Write the
     * freshly reset QEMU GIC state back to HVF so pending/active interrupts,
     * redistributor state, and ICH list registers do not survive a guest
     * system reset.
     */
    hvf_gicv3_put(&hs->gicv3_state);
}

static bool gicv3_is_hvf(void *opaque)
{
    return hvf_enabled() && hvf_irqchip_in_kernel();
}

static int hvf_gic_opaque_state_save(void *opaque)
{
    HVFGICv3State *gic = opaque;
    hv_gic_state_t gic_state;
    hv_return_t err;
    size_t size;

    gic_state = hv_gic_state_create();
    if (gic_state == NULL) {
        error_report("hvf: vgic: failed to create hv_gic_state_create.");
        return 1;
    }

    err = hv_gic_state_get_size(gic_state, &size);
    gic->size = size;
    if (err != HV_SUCCESS) {
        error_report("hvf: vgic: failed to get GIC state size.");
        os_release(gic_state);
        return 1;
    }

    gic->state = g_malloc(gic->size);

    err = hv_gic_state_get_data(gic_state, gic->state);
    if (err != HV_SUCCESS) {
        error_report("hvf: vgic: failed to get GIC state.");
        os_release(gic_state);
        return 1;
    }

    os_release(gic_state);
    return 0;
}

static int hvf_gic_opaque_state_free(void *opaque)
{
    HVFGICv3State *gic = opaque;
    g_free(gic->state);
    gic->state = NULL;
    gic->size = 0;
    return 0;
}

static int hvf_gic_opaque_state_restore(void *opaque, int version_id)
{
    HVFGICv3State *gic = opaque;
    hv_return_t err;

    if (!gic->size) {
        return 0;
    }

    err = hv_gic_set_state(gic->state, gic->size);
    if (err != HV_SUCCESS) {
        error_report("hvf: vgic: failed to restore GIC state.");
        return 1;
    }
    return 0;
}

const VMStateDescription vmstate_gicv3_hvf = {
    .name = "arm_gicv3/hvf_gic_state",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = gicv3_is_hvf,
    .pre_save = hvf_gic_opaque_state_save,
    .post_save = hvf_gic_opaque_state_free,
    .post_load = hvf_gic_opaque_state_restore,
    .fields = (VMStateField[]) {
        VMSTATE_UINT32(size, HVFGICv3State),
        VMSTATE_VBUFFER_ALLOC_UINT32(state, HVFGICv3State, 0, 0, size),
        VMSTATE_END_OF_LIST()
    },
};

static void hvf_gicv3_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ARMGICv3CommonClass *agcc = ARM_GICV3_COMMON_CLASS(klass);
    HVFARMGICv3Class *kgc = HVF_GICV3_CLASS(klass);

    agcc->pre_save = hvf_gicv3_get;
    agcc->post_load = hvf_gicv3_put;
    device_class_set_parent_realize(dc, hvf_gicv3_realize, &kgc->parent_realize);
    device_class_set_parent_reset(dc, hvf_gicv3_reset, &kgc->parent_reset);
}

static const TypeInfo hvf_arm_gicv3_info = {
    .name = TYPE_HVF_GICV3,
    .parent = TYPE_ARM_GICV3_COMMON,
    .instance_size = sizeof(HVFGICv3State),
    .class_init = hvf_gicv3_class_init,
    .class_size = sizeof(HVFARMGICv3Class),
};

static void hvf_gicv3_register_types(void)
{
    type_register_static(&hvf_arm_gicv3_info);
}

type_init(hvf_gicv3_register_types)

#pragma clang diagnostic pop
#endif
