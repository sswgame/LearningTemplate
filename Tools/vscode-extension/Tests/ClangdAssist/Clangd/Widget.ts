// 생성자 초기화와 시그니처 변경 테스트가 함께 쓰는 클래스 한 쌍.
export const kWidgetHeader = `#pragma once
struct Base
{
    explicit Base( int seed ) : _seed{ seed } {}
    virtual ~Base() = default;
    virtual int get( int a, int b = 2 ) const;
    int _seed;
};

class Widget : public Base
{
public:
    Widget();
    Widget( int count, const int& limit ) : Base( count ), _count( count ) {} // 한글 주석
    Widget( char ) : Widget() {}
    int get( int a, int b ) const override;

private:
    int _count;
    float _scale = 1.0f;
    unsigned _flag : 1;
    const int& _limit;
    int _values[ 4 ];
};

int use( Widget& widget, Base* base );
`;

export const kWidgetSource = `#include "widget.h"
#define TWICE( x ) ( ( x ) * 2 )
namespace
{
    const int kLimit = 8;
}

Widget::Widget()
    : _flag{ 1 }
    , Base{ 0 }
    , _limit{ kLimit }
{
}

int Base::get( int a, int b ) const { return a + b; }

int Widget::get( int a, int b ) const
{
    return a - b;
}

int use( Widget& widget, Base* base )
{
    int sum = widget.get( widget.get( 1, 2 ), TWICE( 3 ) );
    sum += base->get( 4 );
    auto method = &Widget::get;
    return sum + ( widget.*method )( 0, 0 );
}
`;
