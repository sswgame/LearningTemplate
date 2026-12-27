#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/LTCTable.h"

namespace sw
{
    namespace
    {
        struct LTCTableInternal
        {
            static constexpr float32 kValueArray[] = {
#include "Engine/Rendering/Renderer/Lighting/LTCTableData.generated.inl"
            };
        };
        static_assert( sizeof( LTCTableInternal::kValueArray ) / sizeof( float32 ) == static_cast<size_t>( LTCTable::kFloat4Count ) * 4u,
                       "LTCTableData.generated.inl 의 값 수가 표 크기와 다르다 — py -3 -m Scripts make-ltc-table 로 다시 짓는다" );
    } // namespace

    float4 LTCTable::getElement( uint32 index )
    {
        SW_ASSERT( index < kFloat4Count );
        const float32* pValue = LTCTableInternal::kValueArray + static_cast<size_t>( index ) * 4u;
        return float4{ pValue[0], pValue[1], pValue[2], pValue[3] };
    }
} // namespace sw
