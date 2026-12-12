"""prepare.py's text passes on C written here, without the decomp."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prepare  # noqa: E402


def defined(text: str) -> list[str]:
    return [d[2] for d in prepare.definitions(text)]


class ObjectTypes(unittest.TestCase):
    def test_unnamed_struct_object_is_a_definition(self):
        text = "struct {\n    short a;\n    void (*step)(void);\n} data_x = {\n    1, 0,\n};\n"
        self.assertEqual(defined(text), [])
        named = prepare.name_object_types(text)
        self.assertEqual(defined(named), ["data_x"])
        self.assertIn("typedef struct {\n    short a;\n    void (*step)(void);\n} khdays_type_data_x;\n", named)
        self.assertIn("khdays_type_data_x data_x = {\n    1, 0,\n};", named)

    def test_qualifiers_tag_and_dimensions_kept(self):
        named = prepare.name_object_types("const struct Row { int a; } data_rows[16] = { 0 };\n")
        self.assertEqual(defined(named), ["data_rows"])
        self.assertIn("typedef struct Row { int a; } khdays_type_data_rows;", named)
        self.assertIn("const khdays_type_data_rows data_rows[16] = { 0 };", named)

    def test_several_in_one_file_and_bss(self):
        text = "struct { int a; } data_a = { 1 };\nunion { int a; char b; } data_b;\nint data_c = 3;\n"
        self.assertEqual(defined(prepare.name_object_types(text)), ["data_a", "data_b", "data_c"])

    def test_left_alone(self):
        for text in (
            "struct Row { int a; };\n",  # a type, no object
            "typedef struct { int a; } Row;\n",
            "static struct { int a; } s_local = { 1 };\n",  # not a DS object
            "struct { int a; } data_a, data_b;\n",  # two declarators
            "void f(void) {\nstruct { int a; } local = { 1 };\n}\n",  # in a function
        ):
            self.assertEqual(prepare.name_object_types(text), text)


class SharedFunctionRows(unittest.TestCase):
    """A call through an address several overlays share on the DS finds the loaded overlay's
    function. The list must answer at the shared address itself -- the address the call holds
    (prepare.py's thunks): Pete's capture calls 020cc5a8, ov233's or ov291's hook by the class
    loaded, and the game stopped when the hooks were listed at their moved places only."""

    def test_enemy_overlays_hooks_at_the_shared_address(self):
        ds_functions = [
            (0x09770688, 233, "Ov233_NotifyPartsThenBase"),
            (0x09B10688, 291, "Ov291_RequestSubState6AndLatchTarget"),
        ]
        thunks = {
            0x020CC5A8: [(291, "Ov291_RequestSubState6AndLatchTarget"), (233, "Ov233_NotifyPartsThenBase")]
        }
        self.assertEqual(
            prepare.shared_function_rows(thunks, ds_functions),
            [
                (0x020CC5A8, 233, "Ov233_NotifyPartsThenBase"),
                (0x020CC5A8, 291, "Ov291_RequestSubState6AndLatchTarget"),
            ],
        )

    def test_a_class_at_home_keeps_its_own_row(self):
        # ov302 stays at home: its row is already at the shared address, and the union of
        # rows and shared rows lists it once
        ds_functions = [
            (0x020CC64C, 302, "Ov302_InitObjectWithList"),
            (0x0955064C, 214, "Ov214_releaseHandles"),
        ]
        thunks = {0x020CC64C: [(214, "Ov214_releaseHandles"), (302, "Ov302_InitObjectWithList")]}
        rows = sorted(set(ds_functions) | set(prepare.shared_function_rows(thunks, ds_functions)))
        self.assertEqual(
            rows,
            [
                (0x020CC64C, 214, "Ov214_releaseHandles"),
                (0x020CC64C, 302, "Ov302_InitObjectWithList"),
                (0x0955064C, 214, "Ov214_releaseHandles"),
            ],
        )

    def test_no_native_form_no_row(self):
        # a symbol with no C behind it has no native function to list (ds_functions' own rule)
        self.assertEqual(prepare.shared_function_rows({0x020CC5A8: [(233, "Ov233_Ghost")]}, []), [])

    def test_the_crash_builds_siblings_are_all_listed(self):
        # every function several enemy classes share an address for (the thunks' candidates
        # with an enemy among them), at the shared address: 020cc5a8's ov233/ov291 (Pete's
        # capture), 020cc64c's ov214/ov264, 020cc6dc's ov256, 020cc718's ov123, 020cdd60's
        # ov153/ov245 (PETE_REPORT.md's siblings)
        ds_functions = [
            (0x09770688, 233, "Ov233_NotifyPartsThenBase"),
            (0x09B10688, 291, "Ov291_RequestSubState6AndLatchTarget"),
            (0x0951064C, 214, "Ov214_releaseHandles"),
            (0x09A0064C, 264, "Ov264_releaseHandles"),
            (0x09B806DC, 256, "Ov256_RemoveItemsFromScene"),
            (0x09090718, 123, "Ov123_InitNode"),
            (0x09270D60, 153, "Ov153_ConfigHw60Action49ThenAdvance"),
            (0x09810D60, 245, "Ov245_DiveTick"),
        ]
        thunks = {
            0x020CC5A8: [(233, "Ov233_NotifyPartsThenBase"), (291, "Ov291_RequestSubState6AndLatchTarget")],
            0x020CC64C: [(214, "Ov214_releaseHandles"), (264, "Ov264_releaseHandles")],
            0x020CC6DC: [(256, "Ov256_RemoveItemsFromScene")],
            0x020CC718: [(123, "Ov123_InitNode")],
            0x020CDD60: [
                (153, "Ov153_ConfigHw60Action49ThenAdvance"),
                (245, "Ov245_DiveTick"),
            ],
        }
        rows = prepare.shared_function_rows(thunks, ds_functions)
        self.assertEqual(
            [(a, mod) for a, mod, _ in rows],
            [
                (0x020CC5A8, 233),
                (0x020CC5A8, 291),
                (0x020CC64C, 214),
                (0x020CC64C, 264),
                (0x020CC6DC, 256),
                (0x020CC718, 123),
                (0x020CDD60, 153),
                (0x020CDD60, 245),
            ],
        )


if __name__ == "__main__":
    unittest.main()
