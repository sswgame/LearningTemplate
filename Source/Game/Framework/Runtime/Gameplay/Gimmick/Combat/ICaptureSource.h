/**
 * @file ICaptureSource.h
 * @brief 붙잡는 힘장이 붙잡을 수 있는 종류 하나의 인터페이스입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

namespace sw
{
    class GameObjectManager;

    /** @brief `ICaptureSource::capture` 가 새로 넘겨받은 것 하나입니다. `_key` 는 그 종류 안의 번호입니다. */
    struct CapturedObject
    {
        float3 _position{};
        float3 _velocity{};
        uint64 _key{ 0 };
    };

    /**
     * @class ICaptureSource
     * @brief 붙잡을 수 있는 종류 하나입니다(투사체 · 동적 강체. 파티클 · 군집은 이 인터페이스를 더한다). 넘겨받은 동안 그 종류의 물리 · 유도는 멈춥니다.
     * @details 게임 스레드, 틱 밖에서만 부릅니다.
     */
    class ICaptureSource
    {
    public:
        ICaptureSource()          = default;
        virtual ~ICaptureSource() = default;

        ICaptureSource( const ICaptureSource& )            = default;
        ICaptureSource& operator=( const ICaptureSource& ) = default;

        /** @brief @p center 에서 @p radius 안의 것을 많아야 @p maxCount 개 넘겨받아 @p outListTaken 뒤에 붙입니다. */
        virtual void capture( GameObjectManager& manager, const float3& center, float32 radius, uint32 maxCount, vector<CapturedObject>& outListTaken ) = 0;
        /** @brief 쥔 것 @p key 를 @p position 에 둡니다. 없어졌으면 false 입니다. */
        [[nodiscard]] virtual bool drive( GameObjectManager& manager, uint64 key, const float3& position ) = 0;
        /** @brief 쥔 것 @p key 를 @p position 에서 @p velocity 로 놓습니다. */
        virtual void release( GameObjectManager& manager, uint64 key, const float3& position, const float3& velocity ) = 0;
    };
} // namespace sw
