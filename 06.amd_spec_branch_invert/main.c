// Case 06: specialization-constant folding inverts `(kind == 3 || kind == 9)` to true on the
// fallthrough path after `if (kSpec && (kind == 3 || kind == 9)) return;`.
//
// Variants (same SPIR-V module, different VkSpecializationInfo):
//   bad  : kSpec = true   (RX 6800 writes 999 instead of 42 for every invocation)
//   good : kSpec = false  (RX 6800 writes 42, passes)
#include "repro.h"

#include <stdio.h>
#include <stdlib.h>

enum { COUNT = 64 };

typedef struct Push {
    uint64_t input;  // uint32_t[COUNT]
    uint64_t output; // float[COUNT]
} Push;

static void dump_pipeline_isa(Repro *r, VkPipeline pipeline) {
    if (!r->dump_isa) return;
    PFN_vkGetPipelineExecutablePropertiesKHR get_props =
        (PFN_vkGetPipelineExecutablePropertiesKHR)vkGetDeviceProcAddr(
            r->device, "vkGetPipelineExecutablePropertiesKHR");
    PFN_vkGetPipelineExecutableStatisticsKHR get_stats =
        (PFN_vkGetPipelineExecutableStatisticsKHR)vkGetDeviceProcAddr(
            r->device, "vkGetPipelineExecutableStatisticsKHR");
    PFN_vkGetPipelineExecutableInternalRepresentationsKHR get_irs =
        (PFN_vkGetPipelineExecutableInternalRepresentationsKHR)vkGetDeviceProcAddr(
            r->device, "vkGetPipelineExecutableInternalRepresentationsKHR");
    if (!get_props) return;

    FILE *f = fopen(r->dump_isa, "wb");
    if (!f) {
        repro_log("cannot open --dump-isa '%s'", r->dump_isa);
        return;
    }
    VkPipelineInfoKHR pi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR, .pipeline = pipeline };
    uint32_t count = 0;
    get_props(r->device, &pi, &count, NULL);
    VkPipelineExecutablePropertiesKHR *props = calloc(count ? count : 1, sizeof(*props));
    for (uint32_t i = 0; i < count; ++i)
        props[i].sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR;
    get_props(r->device, &pi, &count, props);

    for (uint32_t i = 0; i < count; ++i) {
        fprintf(f, "==== executable %u: %s (%s), subgroup size %u\n", i, props[i].name,
                props[i].description, props[i].subgroupSize);
        VkPipelineExecutableInfoKHR ei = {
            .sType           = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR,
            .pipeline        = pipeline,
            .executableIndex = i,
        };
        if (get_stats) {
            uint32_t sc = 0;
            get_stats(r->device, &ei, &sc, NULL);
            VkPipelineExecutableStatisticKHR *st = calloc(sc ? sc : 1, sizeof(*st));
            for (uint32_t j = 0; j < sc; ++j)
                st[j].sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR;
            get_stats(r->device, &ei, &sc, st);
            for (uint32_t j = 0; j < sc; ++j) {
                switch (st[j].format) {
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
                    fprintf(f, "%s: %s\n", st[j].name, st[j].value.b32 ? "true" : "false");
                    break;
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
                    fprintf(f, "%s: %lld\n", st[j].name, (long long)st[j].value.i64);
                    break;
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
                    fprintf(f, "%s: %llu\n", st[j].name, (unsigned long long)st[j].value.u64);
                    break;
                case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR:
                    fprintf(f, "%s: %g\n", st[j].name, st[j].value.f64);
                    break;
                default: break;
                }
            }
            free(st);
        }
        if (get_irs) {
            uint32_t ic = 0;
            get_irs(r->device, &ei, &ic, NULL);
            VkPipelineExecutableInternalRepresentationKHR *ir = calloc(ic ? ic : 1, sizeof(*ir));
            for (uint32_t j = 0; j < ic; ++j)
                ir[j].sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR;
            get_irs(r->device, &ei, &ic, ir);
            for (uint32_t j = 0; j < ic; ++j) {
                if (ir[j].dataSize) ir[j].pData = malloc(ir[j].dataSize);
            }
            get_irs(r->device, &ei, &ic, ir);
            for (uint32_t j = 0; j < ic; ++j) {
                fprintf(f, "---- %s (%s)\n", ir[j].name, ir[j].description);
                if (ir[j].isText && ir[j].pData) {
                    size_t len = ir[j].dataSize;
                    while (len && ((const char *)ir[j].pData)[len - 1] == '\0') --len;
                    fwrite(ir[j].pData, 1, len, f);
                    fputc('\n', f);
                } else {
                    fprintf(f, "<binary, %zu bytes>\n", ir[j].dataSize);
                }
                free(ir[j].pData);
            }
            free(ir);
        }
    }
    free(props);
    fclose(f);
    repro_log("dumped %u executables to %s", count, r->dump_isa);
}

int main(int argc, char **argv) {
    Repro r;
    repro_init(&r, argc, argv, "06.amd_spec_branch_invert");

    VkBool32 k_spec = VK_TRUE;
    if (repro_variant_is(&r, "bad")) {
        k_spec = VK_TRUE;
    } else if (repro_variant_is(&r, "good")) {
        k_spec = VK_FALSE;
    } else {
        repro_log("unknown variant '%s' (expected bad | good)", r.variant);
        repro_finish(&r, REPRO_SETUP_FAILED);
    }

    ReproBuffer input  = repro_buffer(&r, COUNT * sizeof(uint32_t));
    ReproBuffer output = repro_buffer(&r, COUNT * sizeof(float));
    uint32_t   *kinds  = input.mapped;
    for (uint32_t i = 0; i < COUNT; ++i) {
        kinds[i] = 1u; // neither 3 nor 9 -> fallthrough must write 42.0
    }

    VkShaderModule   module = repro_shader(&r, "amd_spec_branch_invert.spv");
    VkPipelineLayout layout = repro_layout(&r, sizeof(Push));

    VkSpecializationMapEntry entry = { 0, 0, sizeof(VkBool32) };
    VkSpecializationInfo     spec  = {
        .mapEntryCount = 1,
        .pMapEntries   = &entry,
        .dataSize      = sizeof(k_spec),
        .pData         = &k_spec,
    };

    VkComputePipelineCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .flags = r.dump_isa ? VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR |
                                  VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR
                            : 0,
        .stage = {
            .sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage               = VK_SHADER_STAGE_COMPUTE_BIT,
            .module              = module,
            .pName               = "cs_main",
            .pSpecializationInfo = &spec,
        },
        .layout = layout,
    };
    repro_log("creating compute pipeline cs_main (kSpec=%u) ...", (unsigned)k_spec);
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult   res = vkCreateComputePipelines(r.device, VK_NULL_HANDLE, 1, &ci, NULL, &pipeline);
    if (res != VK_SUCCESS) {
        repro_log("vkCreateComputePipelines failed (%d)", (int)res);
        repro_finish(&r, REPRO_PIPELINE_FAIL);
    }
    dump_pipeline_isa(&r, pipeline);

    Push push = { input.address, output.address };
    for (int run = 0; run < r.repeat; ++run) {
        VkCommandBuffer cmd = repro_begin(&r);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, 1, 1, 1);
        repro_submit_wait(&r, cmd);
    }

    const float *result = output.mapped;
    uint32_t     wrong  = 0;
    for (uint32_t i = 0; i < COUNT; ++i) {
        if (result[i] != 42.0f) {
            if (wrong++ < 4) {
                repro_log("output[%u] = %g, expected 42", i, result[i]);
            }
        }
    }
    repro_log("%u of %u values wrong", wrong, COUNT);
    repro_finish(&r, wrong ? REPRO_WRONG : REPRO_PASS);
}
