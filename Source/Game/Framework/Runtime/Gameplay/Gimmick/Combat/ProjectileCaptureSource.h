/**
 * @file ProjectileCaptureSource.h
 * @brief 포탑이 날린 탄을 붙잡는 `ICaptureSource` 구현입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"

#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ICaptureSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ProjectileCaptureSource
     * @brief 포탑이 날린 탄을 넘겨받습니다. 쥔 탄은 `getMutableHeld`(걸음 없음), 놓은 탄은 `getMutableReleased`(힘장이 걷게 한다)에 있습니다.
     * @details 키는 쥔 쪽 탄 id 입니다. 박힌 탄과 태그가 제외 태그와 겹치는 포탑의 탄은 받지 않습니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API ProjectileCaptureSource final : public ICaptureSource
    {
    public:
        REFLECT_BODY( DevReflect );
        ProjectileCaptureSource() = default;

        /** @brief 놓는 탄의 편과 쏜 쪽 번호입니다. */
        void setOwner( int32 team, ProjectileTargetID owner );
        void setExcludedTags( const TagContainer& excludedTags ) { _excludedTags = excludedTags; }
        /** @brief 놓는 탄의 유도 회전 속도(rad/s)입니다. */
        void setTurnRate( float32 turnRate ) { _turnRate = turnRate; }

        void               capture( GameObjectManager& manager, const float3& center, float32 radius, uint32 maxCount, vector<CapturedObject>& outListTaken ) override;
        [[nodiscard]] bool drive( GameObjectManager& manager, uint64 key, const float3& position ) override;
        void               release( GameObjectManager& manager, uint64 key, const float3& position, const float3& velocity ) override;

        ProjectileSimulation& getMutableHeld() { return _held; }
        ProjectileSimulation& getMutableReleased() { return _released; }

    private:
        TagContainer            _excludedTags{};
        ProjectileSimulation    _held{};
        ProjectileSimulation    _released{};
        vector<ProjectileState> _listTakeScratch{};
        vector<ComponentHandle> _listHandleScratch{};
        ProjectileTargetID      _owner{};
        int32                   _team{ 0 };
        float32                 _turnRate{ 0.0f };
    };
} // namespace sw
