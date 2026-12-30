import unittest

from check_rules import check_package, check_size, check_source


class CheckRules(unittest.TestCase):
    def test_comments_are_refused_but_docs_and_urls_pass(self):
        self.assertTrue(check_source("etch/a.blood", "let x = 1 // one"))
        self.assertTrue(check_source("etch/a.blood", "// note"))
        self.assertFalse(check_source("etch/a.blood", '/// Docs.\nlet u = "https://x"'))

    def test_only_the_owning_package_runs_dangerous_programs(self):
        self.assertTrue(check_source("engine/a.blood", 'std.sys.command("umount")'))
        self.assertFalse(check_source("drives/a.blood", 'std.sys.command("umount")'))
        self.assertTrue(check_source("engine/a.blood", 'std.sys.command("pkexec")'))
        self.assertTrue(check_source("source/a.blood", 'std.sys.command("sh")'))

    def test_tests_cannot_touch_real_drives(self):
        real = 'test "x" {\n    provide { std.sys.Host } { unmount(drive)? }\n}\n'
        fake = 'test "y" {\n    provide { Rehearsal, FakeProcess } { unmount(drive)? }\n}\n'
        self.assertTrue(check_source("drives/a_tests.blood", real))
        self.assertFalse(check_source("drives/a_tests.blood", fake))
        self.assertFalse(check_source("drives/a_tests.blood", 'test "z" {\n    provide { std.sys.Host } { list()? }\n}\n' + fake))

    def test_packages_need_tests_and_files_stay_small(self):
        self.assertTrue(check_package("etch", ["etch/etch.blood"]))
        self.assertFalse(check_package("etch", ["etch/etch_tests.blood"]))
        self.assertTrue(check_size("docs/a.png", 2_000_000))


if __name__ == "__main__":
    unittest.main()
