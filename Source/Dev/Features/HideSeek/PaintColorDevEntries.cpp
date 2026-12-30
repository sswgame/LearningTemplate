#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/PaintColorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct PaintColorDevEntries
     * @brief `PaintColorComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PaintColorDevEntries final : DevEntryExtension<PaintColorDevEntries, PaintColorComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Paint.Red", Tooltip = "Red of the paint color on target" )
        float32 getRed() const { return getTarget().getColor()._x; }
        FUNCTION( Watch = "Paint.Strokes", Tooltip = "Brush strokes painted on target" )
        int32 getStrokeCount() const { return static_cast<int32>( getTarget().getStrokes().size() ); }
    };
} // namespace sw

#include "PaintColorDevEntries.cpp.gen.inl"
