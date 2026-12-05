"""
dev-command-reply 회귀 검사. 결과 형식 함수의 성공 글만 감싸고, 실패 · 넘기는 결과 · 다른 람다의 return 은 둔다. 실패 규칙은 원문이 어긋나면 알린다.

실행: python -X utf8 Scripts/refactor/tests/test_dev_command_reply.py (CTest `Scripts.DevCommandReply`). 파일을 쓰지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.dev_command_reply import FAILURE_RULES, apply_failure_rules, collect_forward_names, convert_returns, mask_code  # noqa: E402

SOURCE = """\
static unexpected<DevCommandFailure> fail( const utf8* pVerb );
static string describe( int value );
static DevCommandResult runForward( const vector<string>& listArgument );
DevCommandResult Registry::run( const DevCommandRegistration& command )
{
    return command._pFunc( listArgument );
}
static DevCommandResult runBody( const vector<string>& listArgument )
{
    if ( listArgument.empty() )
        return DevCommandFailure::invalidArguments(); // return "주석"
    if ( listArgument.size() == 2 )
        return fail( "seek" );
    if ( listArgument.size() == 3 )
        return runForward( listArgument );
    const DevCommandResult forwarded = runForward( listArgument );
    if ( forwarded.has_value() == false )
        return forwarded;
    VectorUtil::removeIf( listArgument, []( const string& text ) { return text.empty(); } );
    if ( listArgument.size() == 4 )
        return bOn ? "on; off" : "off";
    if ( listArgument.size() == 5 )
        return bOn ? runForward( listArgument ) : "mixed";
    StringBuilder<64> reply;
    return string( reply.view() );
}
DevCommandFunc _pFunc{ nullptr };
"""


class DevCommandReplyTest(unittest.TestCase):
    def convert(self) -> tuple[str, list[str], list[str]]:
        return convert_returns(SOURCE, collect_forward_names([SOURCE]))

    def test_mask_keeps_length_and_hides_literals(self) -> None:
        masked = mask_code(SOURCE)
        self.assertEqual(len(masked), len(SOURCE))
        self.assertNotIn("주석", masked)
        self.assertNotIn("on; off", masked)

    def test_only_success_text_is_wrapped(self) -> None:
        converted, list_changed, list_manual = self.convert()
        self.assertEqual(len(list_changed), 2)
        self.assertIn('return DevCommandReply::ok( bOn ? "on; off" : "off" );', converted)
        self.assertIn("return DevCommandReply::ok( string( reply.view() ) );", converted)
        for kept in ("return command._pFunc( listArgument );", "return DevCommandFailure::invalidArguments();", 'return fail( "seek" );',
                     "return runForward( listArgument );", "return forwarded;", "return text.empty();"):
            self.assertIn(kept, converted)
        self.assertEqual(len(list_manual), 1)
        self.assertIn('"mixed"', list_manual[0])

    def test_failure_rule_reports_a_moved_original(self) -> None:
        map_text = {rule.path: "" for rule in FAILURE_RULES}
        self.assertEqual(len(apply_failure_rules(map_text)), len(FAILURE_RULES))
        rule = FAILURE_RULES[0]
        map_text = {rule.path: rule.old.replace("\n", "\r\n")}
        apply_failure_rules(map_text)
        self.assertEqual(map_text[rule.path], rule.new.replace("\n", "\r\n"))


if __name__ == "__main__":
    unittest.main()
