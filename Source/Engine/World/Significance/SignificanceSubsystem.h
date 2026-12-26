/**
 * @file SignificanceSubsystem.h
 * @brief 프레임마다 한 번 `SignificanceComponent` 의 단계를 정하는 씬 서브시스템입니다.
 * @details 엔진은 등록 · 차례 나누기 · 이력 구간 · 단계 통지만 갖는다. 태그마다의 점수 함수 · 단계 표 · 단계를 받는 곳은 게임 · 키트가
 *          `registerPolicy` 로 준다(언리얼 Significance Manager 의 태그별 `FSignificanceFunction` · `FPostSignificanceFunction`).
 *          점수는 유효 거리(m, 작을수록 중요)이고 기본은 가장 가까운 `SignificanceSourceComponent` 까지의 거리다. 입력에 카메라 · 가시성이 없어
 *          게임플레이에 닿는 단계가 화면에 따라 갈릴 수 없다(그림만 낮추는 화면 크기는 애니메이션 LOD 의 몫).
 *          원천이 없거나 정책이 없으면 0 단계(매 프레임)다. 상태는 컴포넌트가 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /** @struct SignificanceScoreInput @brief 점수 함수가 받는 것입니다. */
    struct SignificanceScoreInput
    {
        const GameObject& _object;
        float32           _distance; ///< 가장 가까운 원천까지의 거리(m)
    };

    /** @struct SignificancePolicy @brief 태그 하나의 정책입니다. */
    struct SignificancePolicy
    {
        hashed_string                                      _tag{};
        SignificanceTierCatalog                            _table{};
        Delegate<float32( const SignificanceScoreInput& )> _score{};      ///< 유효 거리(m)를 낸다. 비면 `_distance`
        Delegate<void( SignificanceComponent& )>           _onAssigned{}; ///< 단계를 정한 뒤 프레임마다 게임 스레드에서 부른다(틱 앞). 같은 값을 다시 받아도 되게 쓴다
    };

    /** @class SignificanceSubsystem @brief 중요도 단계 배정입니다. */
    class SW_API SignificanceSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "SignificanceSubsystem", MemoryTag::Scene );

        explicit SignificanceSubsystem( GameObjectManager& manager );

        /** @brief 태그의 정책을 겁니다. 구독을 놓으면 풀립니다. 같은 태그가 이미 있으면 오류를 남기고 빈 구독입니다. */
        [[nodiscard]] Subscription registerPolicy( const SignificancePolicy& policy );
        /**
         * @brief 다음 `update` 한 번에만 쓰는 원천 자리를 더합니다. 곧장 잰 거리가 틀리는 곳(링크 경계 너머, `SceneLinkSubsystem`)이며 프레임마다 다시 넣습니다.
         */
        void addFrameSource( const float3& position ) { _listFrameSource.push_back( position ); }

        void update( GameSeconds deltaTime ) override;
        void onSceneCleared() override;

    private:
        /** @brief 걸린 정책 하나입니다. */
        struct Registration
        {
            SignificancePolicy _policy{};
            uint64             _id{ 0 };
        };

        /** @brief 이번 프레임의 대상 하나입니다. */
        struct Entry
        {
            SignificanceComponent*    _pComponent{ nullptr };
            const SignificancePolicy* _pPolicy{ nullptr };
            float32                   _rank{ 0.0f }; ///< 수 제한을 채우는 순서(점수에서 자리 우선권을 뺀 값)
            uint32                    _tagHash{ 0 };
            uint32                    _tier{ 0 };
            bool                      _bScored{ false };
        };

        const SignificancePolicy* findPolicy( const hashed_string& tag ) const;
        void                      releasePolicy( uint64 id );

    private:
        GameObjectManager&   _manager;
        vector<Registration> _listPolicy;
        vector<float3>       _listSource;      ///< 프레임 안에서만 쓰는 작업 목록
        vector<float3>       _listFrameSource; ///< `addFrameSource` 로 받아 다음 갱신이 가져간다
        vector<Entry>        _listEntry;
        vector<uint32>       _listTierCount;
        uint64               _nextPolicyID;
        SubscriptionList<>   _subscriptions; ///< 맨 끝에 둔다 — 먼저 닫혀 해제 함수가 산 멤버만 본다
    };
} // namespace sw
