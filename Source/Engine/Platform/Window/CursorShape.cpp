#include "pch.h"

#include "Engine/Platform/Window/CursorShape.h"

#include "Core/Container/EnumArray.h"

namespace sw
{
    const utf8* toCursorCSSName( CursorShape shape )
    {
        static constexpr auto kArrCSSName = EnumArray<CursorShape, const utf8*>::makeKeyed( {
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
