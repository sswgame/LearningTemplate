/**
 * @file HideSeekNetState.h
 * @brief 숨바꼭질 서버가 클라이언트에 보내는 판 상태와 붓칠 레코드입니다. 받은 값은 읽을 때 개수와 범위를 검사합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeekUserMap.h"
#include "Game/Framework/Runtime/Gameplay/Match/PaintColorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{
    /** @brief 참가자 · 복제 · 놓은 소품 하나의 자리와 모습입니다. */
    struct HideSeekNetBody
    {
        static constexpr float32 kMaxPosition = 100000.0f; ///< 이보다 먼 자리는 거절한다(m)
        static constexpr float32 kMaxScale    = 100.0f;

        float3  _position{ 0.0f, 0.0f, 0.0f };
        float3  _scale{ 1.0f, 1.0f, 1.0f };
        float3  _color{ 1.0f, 1.0f, 1.0f }; ///< 참가자는 스포이트 색, 복제 · 소품은 몸 색
        float32 _yaw{ 0.0f };
        uint32  _owner{ 0 }; ///< 복제의 주인(참가자 차례)
        int32   _pose{ 0 };
        uint8   _bRevealed{ SW_FALSE };
        uint8   _bSeeker{ SW_FALSE };

        static bool isValid( const float3& value, float32 limit )
        {
            const bool bX = HideSeekUserMap::isInRange( value._x, -limit, limit );
            const bool bY = HideSeekUserMap::isInRange( value._y, -limit, limit );
            const bool bZ = HideSeekUserMap::isInRange( value._z, -limit, limit );
            return bX && bY && bZ;
        }

        void serializeState( StateIO& io )
        {
            for ( float3* pValue : { &_position, &_scale, &_color } )
            {
                io.value( pValue->_x );
                io.value( pValue->_y );
                io.value( pValue->_z );
            }
            io.value( _yaw );
            io.value( _owner );
            io.value( _pose );
            io.flag( _bRevealed );
            io.flag( _bSeeker );
            const bool bPlaced = isValid( _position, kMaxPosition ) && isValid( _scale, kMaxScale );
            const bool bLook   = isValid( _color, 1.0f ) && HideSeekUserMap::isInRange( _yaw, -kMaxPosition, kMaxPosition );
            io.check( bPlaced && bLook );
        }
    };

    /** @brief 판 하나의 스냅샷입니다. */
    struct HideSeekNetState
    {
        static constexpr FormatDesc kFormat{ "HSNT" };
        static constexpr uint32     kMaxPlayers    = 16;
        static constexpr uint32     kMaxCloneTotal = 48;

        vector<HideSeekNetBody> _listPlayer{};
        vector<HideSeekNetBody> _listClone{};
        vector<HideSeekNetBody> _listProp{};
        float32                 _elapsed{ 0.0f };
        int32                   _round{ 0 };
        int32                   _winner{ kNoTeam };
        int32                   _wrongPickCount{ 0 };

        void serializeState( StateIO& io )
        {
            io.header( kFormat );
            const auto readBody = []( StateIO& entry, HideSeekNetBody& body )
            { body.serializeState( entry ); };
            io.list( _listPlayer, readBody );
            io.list( _listClone, readBody );
            io.list( _listProp, readBody );
            io.value( _elapsed );
            io.value( _round );
            io.value( _winner );
            io.value( _wrongPickCount );
            const bool bBodies = _listPlayer.size() <= kMaxPlayers && _listClone.size() <= kMaxCloneTotal;
            io.check( bBodies && _listProp.size() <= HideSeekUserMap::kMaxProps );
            io.end();
        }
    };

    /** @brief 몸 하나의 바탕색과 붓 자국입니다. 바뀔 때만 보냅니다. */
    struct HideSeekNetPaint
    {
        static constexpr FormatDesc kFormat{ "HSPT" };

        vector<PaintStroke> _listStroke{};
        float3              _base{ 1.0f, 1.0f, 1.0f };

        void serializeState( StateIO& io )
        {
            io.header( kFormat );
            io.value( _base._x );
            io.value( _base._y );
            io.value( _base._z );
            io.list( _listStroke, []( StateIO& entry, PaintStroke& stroke )
            {
                entry.value( stroke._uv._x );
                entry.value( stroke._uv._y );
                entry.value( stroke._radius );
                entry.value( stroke._color._x );
                entry.value( stroke._color._y );
                entry.value( stroke._color._z );
                const bool bColor = HideSeekNetBody::isValid( stroke._color, 1.0f );
                entry.check( PaintStroke::tryNormalize( stroke ) && bColor );
            } );
            io.check( _listStroke.size() <= PaintStroke::kMaxCount && HideSeekNetBody::isValid( _base, 1.0f ) );
            io.end();
        }
    };
} // namespace sw
