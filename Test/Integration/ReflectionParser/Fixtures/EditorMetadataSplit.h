// EXPECT-GEN: PropertyDesc::MetadataDesc kMeta0{ { PropertyMetadataFlag::HasMinRange | PropertyMetadataFlag::HasMaxRange, 0.0f, 100.0f } }
// EXPECT-NOT-GEN: SW_SHIPPING
// EXPECT-NOT-GEN: Tooltip
// EXPECT-NOT-GEN: UIMaxRange
// EXPECT-NOT-GEN: Inspector
// EXPECT-META: { Row::Target::Type, Row::ReflectField::Tooltip, nullptr, "Split fixture" }
// EXPECT-META: { Row::Target::Property, Row::PropertyField::Tooltip, "_health", "Hit points" }
// EXPECT-META: { Row::Target::Property, Row::PropertyField::UIMax, "_health", nullptr, nullptr, 50.0f }
// EXPECT-META: { Row::Target::Property, Row::PropertyField::Inspector, "_health", "Custom" }
// EXPECT-META: TypeEditorMetadataSource::AutoRegister
// EXPECT-TYPE: sw::fixture::EditorMetadataSplitRecord
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 에디터 메타데이터(툴팁 · 슬라이더 범위 · 인스펙터 확장이 그리는 칸)는 개발 전용 단위(.gen.meta.cpp)로만 가고, 등록 단위(.gen.cpp)에는 런타임 메타데이터(허용 범위)만 남는다.
namespace sw::fixture
{
    REFLECT( Tooltip = "Split fixture" )
    struct EditorMetadataSplitRecord
    {
        REFLECT_BODY();
        PROPERTY( Inspector = Custom, Tooltip = "Hit points", Min = 0, Max = 100, UIMax = 50 )
        int32 _health{ 0 };
    };
} // namespace sw::fixture
