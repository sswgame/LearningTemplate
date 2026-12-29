/**
 * @file SceneLinkSubsystem.h
 * @brief 링크 너머 세계를 언제 읽고 놓는지와 링크의 상태(닫힘 → 읽는 중 → 준비 → 열림)를 정하는 씬 서브시스템입니다.
 * @details
 * - 원하는 세계: 지금 세계(원천이 든 세계)의 링크 가운데 원천(`SignificanceSourceComponent` — 중요도와 같은 게임 입력, 카메라 아님)이 `_preloadDistance` 안에 든 것의
 *   건너편과, 게임 신호(`SceneLinkComponent::setPreloadSignal`)를 켠 링크의 건너편이다. 원천이 하나도 없으면 판단할 수 없으니 모두 원한다. `_openDistance` 안이면 짓는다(`SceneSubLevelSubsystem::releaseBuild`). `_releaseDistance` 밖이면 놓는다(이력 구간).
 * - 누가 든 세계(원천 · `SubLevelMemberComponent`)는 거리와 상관없이 놓지 않는다. 함께 드는 세계 수는 `gv_linkWorldBudget` 이고 넘으면 점수(거리)가 큰 것부터 놓는다.
 * - 세계 트리: 세계는 공간에 평평하게 놓고, 중첩은 돌아가는 링크(`_worldScene` 없이 `_worldName` 만)로 둔다. 남는 세계의 돌아가는 링크가 가리키는 세계도 남긴다.
 * - 세계마다 시계(`SceneLinkComponent::_worldTimeScale`, 링크가 선 세계의 시계 아래)와 환경(`SubLevelEnvironmentComponent` — 보는 자의 세계 것만 켠다)을 둔다.
 * - 열린 링크 너머의 중요도는 문까지 간 거리로 잰다(`SignificanceSubsystem::addFrameSource`).
 * - 에셋은 `SceneSubsystem::preloadScene` 이 앞당겨 읽는다. 스트리밍하는 씬에서는 출구 둘레 셀을 `SceneStreamingSubsystem::setLinkSources` 로 올리고, 셀이 올라야 열린다.
 * - 로딩 전환(`SceneLinkTransition::Loading`)은 넘은 몸이 생긴 뒤에 건너편을 짓고 옮긴다. 떠난 세계는 지금 세계가 아니게 되어 다음 갱신에 놓인다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class Scene;
    class SceneLinkComponent;

    /** @class SceneLinkSubsystem @brief 파일 머리말 참고. */
    REFLECT( DevReflect )
    class SW_API SceneLinkSubsystem final : public ISceneSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 소속은 컴포넌트가 들고 나머지는 다시 정한다
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "SceneLinks", MemoryTag::Scene );

        explicit SceneLinkSubsystem( GameObjectManager& manager );

        /** @brief 이 매니저의 로드된 씬이 플레이 중이면 `advance` 를 부릅니다. */
        void update( GameSeconds deltaTime ) override;
        void onSceneCleared() override;
        /** @brief @p object 가 든 세계(하위 레벨 이름)입니다. 적힌 소속(`SubLevelMemberComponent`)이 없으면 지은 하위 레벨이고, 비면 바탕 씬입니다. */
        string findWorld( const GameObject& object ) const;
        /**
         * @brief 두 오브젝트가 같은 세계에 있으면 true 입니다. 세계는 공간에 평평하게 놓여 있어 거리 · 광선만으로는 갈리지 않으니, 대상을 고르거나 탄이 맞는 쪽이 함께 묻습니다.
         * @details 글을 새로 만들지 않아 프레임마다 후보 수만큼 불러도 된다. 소속 쓰기(`SubLevelMemberComponent::assign`)는 틱 밖이라 병렬 틱에서 읽어도 된다.
         */
        [[nodiscard]] bool areInSameWorld( const GameObject& first, const GameObject& second ) const;
        /**
         * @brief 링크 없이 연 세계(영역 선포의 새 세계)의 배속을 적습니다(세계 시계 기준). 하위 레벨 @p world 가 서 있는 동안 링크 세계처럼 시계를 둡니다.
         * @details 세이브에 싣지 않으니 여는 쪽이 프레임마다 다시 적어도 됩니다(같은 값이면 바뀌는 것이 없다).
         */
        void setWorldTimeScale( const string& world, float32 scale );

    private:
        /** @brief 원천 하나 — 자리와 든 세계입니다. 프레임 안에서만 씁니다. */
        struct Source
        {
            float3 _position{};
            string _world;
        };

        /** @brief 이번 프레임에 원하는 세계 하나입니다. */
        struct SubLevelRequest
        {
            string                    _name;
            const SceneLinkComponent* _pLink{ nullptr }; ///< 세계를 올릴 데이터. 누가 들어 있어 남기기만 하면 nullptr
            float32                   _score{ 0.0f };    ///< 가장 가까운 원천까지의 거리(m). 작을수록 먼저
            bool                      _bBuild{ false };
            bool                      _bKeep{ false };      ///< 누가 들어 있거나 기다린다 — 상한과 상관없이 남긴다
            bool                      _bRequested{ false }; ///< 게임 신호로 원한다 — 상한 안에서 거리보다 먼저
        };

        /** @brief 링크 하나의 이번 프레임 판정입니다. */
        struct LinkFrame
        {
            SceneLinkComponent* _pLink{ nullptr };
            bool                _bWanted{ false };
        };

        /** @brief 링크 없이 연 세계에 적힌 배속입니다. */
        struct DeclaredScale
        {
            string  _world;
            float32 _scale{ 1.0f };
        };

        /** @brief 세계 하나의 시계입니다. */
        struct SubLevelClock
        {
            string _world;
            uint16 _clock{ 0 };
        };

        /** @brief 남는 세계에서 돌아가는 링크(씬 없이 세계 이름만 든 것)의 세계를 함께 남긴다. */
        void keepReturnWorlds();
        /** @brief 세계마다 시계를 두고 앵커와 넘어온 오브젝트를 그 시계에 건다. */
        void applyWorldClocks();
        /** @brief 보는 자가 든 세계의 환경만 켠다. */
        void applyWorldEnvironment();
        /** @brief 링크 너머 화면(`SceneLinkViewComponent`)은 링크가 열린 동안만 켠다. */
        void applyViews();
        /** @brief 열린 문에 걸친 몸(`SceneLinkStraddleComponent`)의 사본을 건너편에 맞춘다. */
        void applyStraddles();
        /** @brief 열린 링크 너머를 중요도 원천으로 넣는다(원천이 선 세계의 링크만). */
        void applySignificance();
        void releaseCrossedObjects( Scene& scene );
        void holdExistingWorlds();
        void collectSources();
        void collectRequests();
        void addRequest( const SubLevelRequest& request );
        /** @brief 누가 든 세계 @p world 를 거리 · 상한과 상관없이 남긴다. 이미 요청이 있으면 표시만 바꾼다(넘어온 오브젝트마다 불린다). */
        void addKeepRequest( const string& world );
        void applyRequests( Scene& scene );
        void updateLinks();
        bool isHeld( string_view name ) const;
        /** @brief `findWorld` 의 복사 없는 판입니다. 하위 레벨이나 소속이 바뀌기 전까지만 씁니다. */
        string_view findWorldName( const GameObject& object ) const;
        /** @brief 씬 @p scene 의 링크를 한 프레임 진행합니다(게임 스레드 · 틱 밖). */
        FUNCTION( TestCallable )
        void advance( Scene& scene );

    private:
        GameObjectManager& _manager;
        PROPERTY( NoSave )
        vector<string>                    _listHeld; ///< 링크가 올린(또는 이어받은) 하위 레벨 이름
        vector<Source>                    _listSource;
        vector<SubLevelRequest>           _listRequest;
        vector<LinkFrame>                 _listLink;
        vector<const SceneLinkComponent*> _listOpenDoor; ///< 이번 프레임에 걸칠 수 있는 열린 문
        vector<StreamingSource>           _listStreamingSource;
        vector<SubLevelClock>             _listClock;         ///< 배속이 다른 세계의 시계. 세계를 놓을 때 지운다
        vector<DeclaredScale>             _listDeclaredScale; ///< 링크 없이 연 세계의 배속(`setWorldTimeScale`)
        uint8                             _bFedSources : 1;   ///< 링크 원점을 넣어 두었다 — 비면 빈 목록을 한 번 더 넣는다
    };
} // namespace sw
