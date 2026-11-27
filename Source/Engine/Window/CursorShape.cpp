#include "pch.h"

#include "Engine/Window/CursorShape.h"

#include "Core/Container/EnumArray.h"

namespace sw
{
    const utf8* CursorShapeUtil::toCSSName( CursorShape shape )
    {
        static constexpr auto kArrCSSName = makeKeyedEnumTable<CursorShape, const utf8*>( {
            {           CursorShape::Arrow,     "default"},
            {            CursorShape::Hand,     "pointer"},
            {        CursorShape::TextBeam,        "text"},
            {CursorShape::ResizeHorizontal,   "ew-resize"},
            {  CursorShape::ResizeVertical,   "ns-resize"},
            {      CursorShape::NotAllowed, "not-allowed"},
        } );
        return kArrCSSName[shape];
    }
} // namespace sw
