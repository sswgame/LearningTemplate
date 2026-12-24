/**
 * @file HideSeekUserMap.h
 * @brief 숨바꼭질에서 플레이어가 놓은 소품의 배치(사용자 맵)입니다. 로컬 저장소 슬롯 하나에 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    /** @brief 놓은 소품 하나입니다. 자리는 판 소유자에서 잰 값이라 판을 옮겨도 그대로 씁니다. */
    struct HideSeekUserMapProp
    {
        float3 _offset{ 0.0f, 0.0f, 0.0f };
        float3 _color{ 1.0f, 1.0f, 1.0f }; ///< sRGB
    };

    /** @brief 사용자 맵 하나입니다. 파일은 손댈 수 있으므로 읽을 때 개수와 값을 검사합니다. */
    struct HideSeekUserMap
    {
        static constexpr FormatDesc kFormat{ "HSMP" };
        static constexpr uint32     kMaxProps  = 64;
        static constexpr float32    kMaxOffset = 1000.0f; ///< 소유자에서 이보다 먼 자리는 거절한다(m)

        vector<HideSeekUserMapProp> _listProp{};

        static bool isInRange( float32 value, float32 low, float32 high ) { return MathUtil::isFinite( value ) && low <= value && value <= high; }

        static bool isValid( const HideSeekUserMapProp& prop )
        {
            const float3& offset = prop._offset;
            const float3& color  = prop._color;
            const bool    bOffset =
                isInRange( offset._x, -kMaxOffset, kMaxOffset ) && isInRange( offset._y, -kMaxOffset, kMaxOffset ) && isInRange( offset._z, -kMaxOffset, kMaxOffset );
            const bool bColor = isInRange( color._x, 0.0f, 1.0f ) && isInRange( color._y, 0.0f, 1.0f ) && isInRange( color._z, 0.0f, 1.0f );
            return bOffset && bColor;
        }

        void serializeState( StateIO& io )
        {
            io.header( kFormat );
            io.list( _listProp, []( StateIO& entry, HideSeekUserMapProp& prop )
            {
                entry.value( prop._offset._x );
                entry.value( prop._offset._y );
                entry.value( prop._offset._z );
                entry.value( prop._color._x );
                entry.value( prop._color._y );
                entry.value( prop._color._z );
                entry.check( isValid( prop ) );
            } );
            io.check( _listProp.size() <= kMaxProps );
            io.end();
        }
    };
} // namespace sw
