"""
include_closure 의 회귀 검사: 찾는 차례(따옴표 · 꺾쇠), 전이 닫힘, 강제 포함, 매크로 포함, 내용 해시.

실행: python -X utf8 Scripts/common/tests/test_include_closure.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.file_digest import file_sha256  # noqa: E402
from common.fixture_files import write_fixture_file as write  # noqa: E402
from common.include_closure import IncludeClosure  # noqa: E402
from common.result_cache import make_path_key  # noqa: E402


def _key(path: Path) -> str:
    return make_path_key(str(path))


class IncludeClosureTest(unittest.TestCase):
    def test_follows_nested_includes_in_search_order(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            include = root / "include"
            source = write(root / "src/a.cpp", '#include "local.h"\n#include <shared.h>\n#include <system_only>\n')
            local = write(root / "src/local.h", '#  include "deep/x.h"\n')
            shadowed = write(include / "local.h")   # 따옴표 include 는 포함한 파일의 폴더가 먼저다
            deep = write(include / "deep/x.h", "#if 0\n#include \"cond.h\"\n#endif\n")
            conditional = write(include / "cond.h")
            shared = write(include / "shared.h")
            write(root / "src/shared.h")   # 꺾쇠 include 는 포함한 파일의 폴더를 보지 않는다
            closure = IncludeClosure()
            self.assertEqual(closure.collect_paths(source, [include]), {_key(source), _key(local), _key(deep), _key(conditional), _key(shared)})
            self.assertNotIn(_key(shadowed), closure.collect_paths(source, [include]))
            list_file = closure.collect(str(source), [], (_key(include),))
            self.assertEqual(list_file, sorted(list_file))
            self.assertEqual(dict(list_file)[_key(deep)], file_sha256(deep))

    def test_forced_include_adds_and_macro_include_returns_none(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pch = write(root / "pch.h", '#include "base.h"\n')
            base = write(root / "base.h")
            source = write(root / "a.cpp")
            closure = IncludeClosure()
            self.assertEqual({path for path, _ in closure.collect(str(source), [str(pch)], ())}, {_key(source), _key(pch), _key(base)})
            write(root / "b.cpp", "#include SOME_MACRO\n")
            self.assertIsNone(closure.collect_paths(root / "b.cpp", []))
            self.assertIsNone(closure.collect(str(source), [str(root / "b.cpp")], ()), "강제 포함의 닫힘이 열려 있으면 TU 도 열려 있다")


if __name__ == "__main__":
    unittest.main()
