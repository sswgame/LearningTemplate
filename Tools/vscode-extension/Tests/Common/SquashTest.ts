import { test } from 'node:test';
import assert from 'node:assert/strict';
import { padParens } from '../../Source/Common/CppText';

test('괄호 안쪽 공백: 빈 괄호와 문자열 속 괄호는 그대로', () => {
    assert.equal(padParens('int area(int scale) const override'), 'int area( int scale ) const override');
    assert.equal(padParens('void draw() const'), 'void draw() const');
    assert.equal(padParens('void run(void (*callback)(int), const char* text = "(")'), 'void run( void ( *callback )( int ), const char* text = "(" )');
    assert.equal(padParens('f( a,  b )'), 'f( a,  b )');
    assert.equal(padParens('g(  )'), 'g()');
});
