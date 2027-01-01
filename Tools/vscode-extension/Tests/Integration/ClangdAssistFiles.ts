// VS Code 시나리오의 작업 영역 파일.
export const FILES: Record<string, string> = {
    'shapes.h': `#pragma once
struct Box
{
    Box();
    int area() const;
    int _width;
    int _height;
};
`,
    'shapes.cpp': `#include "shapes.h"
Box::Box()
    : _height{ 1 }
    , _width{ 2 }
{
}
int Box::area() const
{
    return _width * _height;
}
`,
    'logic.cpp': `int pick(bool a, bool b)
{
    if (a)
    {
        if (b)
        {
            return 1;
        }
    }
    return 0;
}
bool neither(bool a, bool b)
{
    return !a && !b;
}
int larger(int x, int y)
{
    if (x > y)
        return x;
    else
        return y;
}
`,
    'value.h': `#pragma once
struct Value
{
    int _number;
};
`,
    // 줄바꿈이 섞인 파일
    'mixed.h': '#pragma once\r\nstruct Mixed;\nstruct Other;\r\n',
    'value.cpp': `#include "value.h"
int read(const Value& value) { return value._number; }
`,
};
