"""The device-report checker (tools/check_device_report.py): the decisions
the runtime makes as it starts, walked over a profile JSON the way
vulkan.gpuinfo.org writes one, and what each answers — the features a
device must have, the ones it may fall back from, the limits a floor is
drawn under, and the paths a device is put on by them.
"""
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import check_device_report as cdr  # noqa: E402


def report_of(over=None, **more):
    """A gpuinfo profile document: every feature the runtime needs is set,
    every limit at or above its floor, and `over` overrides the JSON."""
    formats = {}
    for name in cdr.TEXTURE_FORMATS + cdr.BC_FORMATS:
        entry = formats.setdefault("VK_FORMAT_" + name, {"VkFormatProperties": {"optimalTilingFeatures": set()}})
        entry["VkFormatProperties"]["optimalTilingFeatures"].update({"VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT",
                                                                     "VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT"})
    for name in cdr.TARGET_FORMATS_USED + cdr.TARGET_FORMATS_OTHER + ["R8G8B8A8_UNORM", "B8G8R8A8_UNORM"]:
        entry = formats.setdefault("VK_FORMAT_" + name, {"VkFormatProperties": {"optimalTilingFeatures": set()}})
        entry["VkFormatProperties"]["optimalTilingFeatures"].update({"VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT",
                                                                     "VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT",
                                                                     "VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT",
                                                                     "VK_FORMAT_FEATURE_BLIT_SRC_BIT",
                                                                     "VK_FORMAT_FEATURE_BLIT_DST_BIT",
                                                                     "VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT"})
    for name, bits in [("D24_UNORM_S8_UINT", {"VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT",
                                              "VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT"}),
                       ("D32_SFLOAT_S8_UINT", {"VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT"})]:
        formats["VK_FORMAT_" + name] = {"VkFormatProperties": {"optimalTilingFeatures": bits}}
    document = {
        "profiles": {"p": {"label": "Test Phone", "api-version": "1.3.0"}},
        "capabilities": {"c": {
            "features": {"VkPhysicalDeviceFeatures": {
                "robustBufferAccess": True, "textureCompressionBC": True, "occlusionQueryPrecise": True,
                "samplerAnisotropy": True, "dynamicRendering": True, "extendedDynamicState": True,
                "pipelineCreationCacheControl": True, "shaderDrawParameters": True,
                "shaderSampledImageArrayNonUniformIndexing": True,
                "descriptorBindingSampledImageUpdateAfterBind": True,
                "descriptorBindingPartiallyBound": True,
                "descriptorBindingUpdateUnusedWhilePending": True,
                "shaderSampledImageArrayDynamicIndexing": True,
                "graphicsPipelineLibrary": True, "multiDraw": True, "presentId": True, "presentWait": True,
            }},
            "properties": {
                "VkPhysicalDeviceProperties": {"vendorID": 0x13B5, "deviceName": "Mali-G77",
                                               "driverInfo": "v1.r54p1-01eac0.aabbcc"},
                "VkPhysicalDeviceDescriptorIndexingProperties": {
                    "maxPerStageDescriptorUpdateAfterBindSampledImages": cdr.IMAGE_COUNT,
                    "maxDescriptorSetUpdateAfterBindSampledImages": cdr.IMAGE_COUNT,
                    "maxPerStageDescriptorUpdateAfterBindSamplers": cdr.SAMPLER_COUNT,
                    "maxDescriptorSetUpdateAfterBindSamplers": cdr.SAMPLER_COUNT,
                    "maxPerStageDescriptorUpdateAfterBindStorageBuffers": 8,
                    "maxDescriptorSetUpdateAfterBindStorageBuffers": 8,
                    "maxPerStageUpdateAfterBindResources": cdr.IMAGE_COUNT + 2 + 1,
                    "maxUpdateAfterBindDescriptorsInAllPools": cdr.IMAGE_COUNT + cdr.SAMPLER_COUNT,
                },
                "VkPhysicalDeviceVulkan11Properties": {"subgroupSize": 4,
                                                       "subgroupSupportedStages": ["VK_SHADER_STAGE_FRAGMENT_BIT"],
                                                       "subgroupSupportedOperations": ["VK_SUBGROUP_FEATURE_BALLOT_BIT"]},
                "VkPhysicalDeviceLimits": {"maxBoundDescriptorSets": 4, "maxPerStageDescriptorStorageBuffers": 31,
                                           "maxDescriptorSetUniformBuffersDynamic": 8,
                                           "maxUniformBufferRange": 1 << 14, "maxPushConstantsSize": 256,
                                           "maxVertexOutputComponents": 4 * (cdr.RECORD_LOCATION + 1),
                                           "maxFragmentInputComponents": 4 * (cdr.RECORD_LOCATION + 1),
                                           "maxDrawIndexedIndexValue": 0xFFFFFFFF,
                                           "framebufferColorSampleCounts": ["VK_SAMPLE_COUNT_4_BIT", "VK_SAMPLE_COUNT_2_BIT", "VK_SAMPLE_COUNT_1_BIT"],
                                           "framebufferDepthSampleCounts": ["VK_SAMPLE_COUNT_4_BIT", "VK_SAMPLE_COUNT_2_BIT", "VK_SAMPLE_COUNT_1_BIT"],
                                           "framebufferStencilSampleCounts": ["VK_SAMPLE_COUNT_4_BIT", "VK_SAMPLE_COUNT_2_BIT", "VK_SAMPLE_COUNT_1_BIT"],
                                           "maxStorageBufferRange": 1 << 30,
                                           "supportedDepthResolveModes": ["VK_RESOLVE_MODE_SAMPLE_ZERO_BIT"]},
            },
            "extensions": {"VK_KHR_swapchain": {}, "VK_KHR_image_format_list": {},
                           "VK_EXT_pipeline_creation_feedback": {}, "VK_EXT_descriptor_indexing": {},
                           "VK_KHR_pipeline_library": {}, "VK_EXT_graphics_pipeline_library": {},
                           "VK_EXT_multi_draw": {}, "VK_KHR_sampler_mirror_clamp_to_edge": {}},
            "formats": {name: {"VkFormatProperties": {"optimalTilingFeatures": sorted(bits)}}
                        for name, bits in ((name, bits["VkFormatProperties"]["optimalTilingFeatures"])
                                           for name, bits in formats.items())},
        }},
    }
    for kind in ("properties", "features", "extensions", "formats"):
        for name, given in (over or {}).get(kind, {}).items():
            if isinstance(given, dict):
                document["capabilities"]["c"][kind][name].update(given)
            else:
                document["capabilities"]["c"][kind][name] = given
    return document


def status_of(over, item):
    return dict((line, detail) for status, line, detail in cdr.walk(cdr.Report(report_of(**over))).lines
                if status in ("PASS", "FALLBACK", "FAIL", "WARN", "UNKNOWN"))


class DeviceReport(unittest.TestCase):
    """One synthetic device at a time, against the checks the runtime starts with."""

    def test_a_device_with_everything_runs_and_its_paths_are_said(self):
        walk = cdr.walk(cdr.Report(report_of()))
        self.assertIsNone(walk.refused)
        self.assertEqual(walk.paths, ["dynamic rendering", "BC by the driver", "a record a pixel", "shadow"])

    def test_a_device_without_what_it_needs_is_refused_with_the_reason(self):
        over = {"features": {"VkPhysicalDeviceFeatures": {"robustBufferAccess": False,
                                                          "dynamicRendering": False,
                                                          "extendedDynamicState": False,
                                                          "shaderDrawParameters": False,
                                                          "shaderSampledImageArrayNonUniformIndexing": False,
                                                          "descriptorBindingSampledImageUpdateAfterBind": False,
                                                          "descriptorBindingPartiallyBound": False,
                                                          "descriptorBindingUpdateUnusedWhilePending": False}}}
        # A 1.1 report without the indexing extension: its features are answered no.
        document = report_of(over)
        document["profiles"]["p"]["api-version"] = "1.1.0"
        document["capabilities"]["c"].pop("extensions", None)
        walk = cdr.walk(cdr.Report(document))
        self.assertEqual(walk.refused, "descriptor indexing (update after bind, partially bound, "
                                       "update unused while pending): the device lacks descriptor indexing, "
                                       "which the renderer needs")

    def test_a_device_without_a_depth_format_is_refused_by_the_renderer(self):
        over = {"formats": {"VK_FORMAT_D24_UNORM_S8_UINT": {"VkFormatProperties": {"optimalTilingFeatures": []}},
                            "VK_FORMAT_D32_SFLOAT_S8_UINT": {"VkFormatProperties": {"optimalTilingFeatures": []}}}}
        report = report_of(over)
        report["capabilities"]["c"]["formats"]["VK_FORMAT_D24_UNORM_S8_UINT"]["VkFormatProperties"]["optimalTilingFeatures"] = []
        report["capabilities"]["c"]["formats"]["VK_FORMAT_D32_SFLOAT_S8_UINT"]["VkFormatProperties"]["optimalTilingFeatures"] = []
        walk = cdr.walk(cdr.Report(report))
        self.assertEqual(walk.refused, "depth format: renderer: no depth format")

    def test_an_adreno_decodes_its_bc_in_software(self):
        over = {"properties": {"VkPhysicalDeviceProperties": {"vendorID": cdr.VENDOR_QUALCOMM}}}
        walk = cdr.walk(cdr.Report(report_of(over)))
        self.assertIn("BC textures (textureCompressionBC)", [line for _, line, _ in walk.fallbacks]
                      if isinstance(walk.fallbacks[0], tuple) else walk.fallbacks)

    def test_a_mali_runs_a_record_a_pixel_and_an_old_driver_keeps_no_cache(self):
        # The document is a Mali already: a subgroup ballot is offered and a
        # record a pixel is the form it draws with.
        walk = cdr.walk(cdr.Report(report_of()))
        self.assertIn("a record a pixel", walk.paths)
        # r38 or later keeps the pipeline cache on disk as it grows.
        self.assertEqual([(status, detail) for status, item, detail in walk.lines
                          if item == "pipeline cache on disk"], [("PASS", "written as it grows, read at the next start")])
        # Before r38 it is kept for the run only, and the summary says where to turn it on.
        old = report_of()
        old["capabilities"]["c"]["properties"]["VkPhysicalDeviceProperties"]["driverInfo"] = "v1.r31p0-01eac0.aabbcc"
        walk = cdr.walk(cdr.Report(old))
        self.assertEqual([(status, detail) for status, item, detail in walk.lines
                          if item == "pipeline cache on disk"],
                         [("FALLBACK", "kept for the run only under a Mali driver older than r38"
                                       " (MW2_PERSIST_PIPELINE_CACHE=1, Settings > Keep pipeline cache between runs)")])

    def test_the_frame_arena_is_sized_by_what_one_storage_buffer_reaches(self):
        # 512 MB wanted over three slots: a range that cannot hold 32 MB fails the device.
        over = {"properties": {"VkPhysicalDeviceLimits": {"maxStorageBufferRange": 8 << 20}}}
        walk = cdr.walk(cdr.Report(report_of(over)))
        self.assertTrue(any(status == "FAIL" and "frame arena" in item for status, item, _ in walk.lines))

    def test_the_driver_s_release_is_read_out_of_the_report(self):
        report = cdr.Report(report_of())
        self.assertEqual(report.release(), "r54p1")

    def test_a_number_that_is_not_a_report_id_or_a_file_is_said(self):
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaises(SystemExit):
                cdr.load(str(Path(folder, "nowhere.json")), folder)


if __name__ == "__main__":
    unittest.main()
