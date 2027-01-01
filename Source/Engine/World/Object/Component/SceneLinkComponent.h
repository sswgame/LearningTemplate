/**
 * @file SceneLinkComponent.h
 * @brief 링크 — 경계(사각형 문 또는 닫힌 상자)와 출구입니다. 넘어간 것은 출구 쪽으로 옮겨집니다.
 * @details 세계는 공간에 평평하게 떨어뜨려 놓고 링크로 잇는다. 링크는 "어디가 경계이고 어디로 가는가"만 들고, 누가 언제 넘는지(서버 판정 · 되돌아오기)는
 *          그 위의 게임플레이(`TeleportTriggerComponent`)가 정한다. 건너편 세계를 언제 읽고 놓는지와 링크가 열렸는지는 `SceneLinkSubsystem` 이 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class SceneLinkSubsystem;

    /** @brief 링크 경계의 모양입니다. 컴포넌트의 로컬 축이며 배율은 따르지 않습니다. */
    ENUM()
    enum class SceneLinkBoundary : uint8
    {
        Rectangle = 0, ///< XY 평면의 사각형. 앞(+Z)에서 뒤로 지나면 넘고, 뒤에서는 넘지 않는다
        Box,           ///< 닫힌 상자. 안팎이 바뀌면 넘는다(짝 상자와 같은 경계로 친다)
    };

    /** @brief 링크를 넘는 방식입니다. */
    ENUM()
    enum class SceneLinkTransition : uint8
    {
        Seamless = 0, ///< 건너편을 미리 읽고 지어 양쪽을 함께 돌린다. 준비되지 않았으면 닫혀 있다
        Loading,      ///< 미리 읽지 않는다. 넘으면 그 자리에서 기다려 건너편을 지은 뒤 옮기고 앞 세계를 내린다
    };

    /** @brief 링크의 상태입니다(`SceneLinkSubsystem` 이 프레임마다 정한다). */
    ENUM()
    enum class SceneLinkState : uint8
    {
        Closed = 0, ///< 건너편을 원하지 않거나 출구가 없다
        Loading,    ///< 씬 문서 · 에셋 · 출구 셀을 읽는 중
        Ready,      ///< 다 읽었고 아직 짓지 않았거나 짓는 중
        Open,       ///< 넘을 수 있다
    };

    /** @brief 로딩 전환에서 건너편을 기다리는 몸 하나입니다. */
    REFLECT()
    struct SW_API SceneLinkPendingTraveler
    {
        REFLECT_BODY();

        PROPERTY()
        GameObjectHandle _traveler{};
        PROPERTY()
        float3 _position{}; ///< 넘은 자리(절대). 기다리는 동안 더 걸어도 이 자리에서 넘긴다
    };

    /**
     * @class SceneLinkComponent
     * @brief 경계와 출구를 드는 씬 컴포넌트입니다.
     * @details 출구는 같은 씬의 오브젝트(`_destination`)이거나 이름(`_exitName` — `_worldName` 세계 안, 비면 바탕 씬)이다. 다른 씬(`_worldScene`)이면 그 씬을
     *          `_worldName` 하위 레벨로 `_worldPosition` 에 놓는다. 출구 오브젝트에 링크가 있으면 그 링크의 자세가 출구이고, 없으면 오브젝트의 루트 자세가 출구다(한쪽 방향 링크).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Scene Link", Tooltip = "Boundary (rectangle door or closed box) that leads to an exit object, possibly in another world", Meta = "Icon=Axes" )
    class SW_API SceneLinkComponent : public SceneComponent
    {
    public:
        /**
         * @struct Path
         * @brief 열린 링크 너머의 점까지 소리 · 시야가 도는 길입니다(입구 쪽 자리와 출구 쪽 자리가 모두 월드 좌표).
         */
        struct Path
        {
            float3  _apparentPosition{}; ///< 링크 너머 점이 보는 쪽에서 있어 보이는 자리(문 너머로 곧게 이은 점)
            float3  _entryPoint{};       ///< 길이 입구 경계를 지나는 점
            float3  _exitPoint{};        ///< 출구 쪽에서 그 점
            float32 _length{ 0.0f };     ///< 보는 점 → 링크 → 대상의 길이(m)
        };
        /** @brief 링크 너머 한 곳입니다(`connectSeamless`). 칸의 뜻은 같은 이름의 프로퍼티와 같다. */
        struct OtherSide
        {
            string   _worldName{}; ///< 비면 바탕 씬
            DataPath _worldScene;  ///< 비면 이미 씬에 있다
            float3   _worldPosition{};
            float3   _worldRotation{};
            string   _exitName{};
            float32  _preloadDistance{ 30.0f };
            bool     _bSeeThrough{ true };
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SceneLinkComponent );

        explicit SceneLinkComponent( GameObject& owner );
        ~SceneLinkComponent() override = default;

        void              setDestination( GameObjectHandle destination ) { _destination = destination; }
        SceneLinkBoundary getBoundary() const { return _boundary; }
        void              setBoundary( SceneLinkBoundary boundary ) { _boundary = boundary; }
        void              setHalfExtents( const float3& halfExtents ) { _halfExtents = halfExtents; }
        const float3&     getHalfExtents() const { return _halfExtents; }
        /** @brief 너머를 @p otherSide 로 바꾸고 끊김 없는 전환(`SceneLinkTransition::Seamless`)으로 둡니다. 여는 · 내리는 거리는 미리 읽을 거리와의 비율을 지켜 함께 늘린다. 같은 값으로 다시 불러도 같다. */
        void connectSeamless( const OtherSide& otherSide );
        /** @brief 넘기 전에 너머를 보이면 true 입니다(`SceneLinkViewComponent`). */
        bool isSeeThrough() const { return _bSeeThrough == SW_TRUE; }

        /** @brief 출구를 정하는 칸(`_destination` 또는 `_exitName`)이 있으면 true 입니다. */
        bool hasExit() const { return _destination.isValid() || _exitName.empty() == false; }
        /** @brief 건너편 세계를 하위 레벨로 올려야 하면 true 입니다. */
        bool isWorldLink() const { return _worldScene.isSet(); }
        /** @brief 건너편이 서야 넘을 수 있는 링크면 true 입니다(하위 레벨 세계이거나 출구 셀을 스트리밍한다). 아니면 늘 열려 있다. */
        bool needsLoad() const { return isWorldLink() || _streamingRadius > 0.0f; }
        /** @brief 지금 넘기를 받으면 true 입니다. 로딩 전환은 늘 받고 건너편이 설 때까지 기다린다. */
        bool           canCross() const { return needsLoad() == false || _transition == SceneLinkTransition::Loading || _state == SceneLinkState::Open; }
        SceneLinkState getState() const { return _state; }

        /** @brief 게임 신호(스킬 장착 · 퀘스트 단계)로 거리와 상관없이 건너편을 미리 읽습니다. 짓고 여는 것은 여전히 거리가 정한다. 끄면 거리 판정만 남는다. */
        void setPreloadSignal( bool bOn ) { _bPreloadSignal = bOn ? SW_TRUE : SW_FALSE; }

        /** @brief 지금 이 링크의 변환입니다. 출구가 없거나 사라졌으면 nullopt 입니다. */
        [[nodiscard]] optional<SceneLinkTransform> computeTransform() const;
        /** @brief 월드 점이 @p previous 에서 @p current 로 가며 경계를 넘었으면 true 입니다. */
        [[nodiscard]] bool isCrossing( const float3& previous, const float3& current ) const;
        /**
         * @brief @p traveler 를 출구로 넘깁니다(`GameObjectManager::traverseLink`, 게임 스레드 · 틱 밖). 다른 세계로 가면 든 세계를 `SubLevelMemberComponent` 에 적습니다.
         * @details 로딩 전환인데 건너편이 아직 서지 않았으면 기다리는 몸으로 적고 true 다 — `SceneLinkSubsystem` 이 건너편을 지은 뒤 다시 부른다.
         * @return 출구가 없으면 false 입니다.
         */
        [[nodiscard]] bool traverse( GameObject& traveler );

        /** @brief 매니저의 열린 링크 가운데 @p from 에서 @p target 까지 가장 짧은 길입니다. 곧장 가는 것이 더 짧으면 nullopt 입니다. */
        [[nodiscard]] static optional<Path> findShortestPath( const GameObjectManager& manager, const float3& from, const float3& target );

    private:
        friend class SceneLinkSubsystem; ///< 상태 · 풀린 출구 · 기다리는 몸을 쓴다

        /** @brief 지금 출구 오브젝트의 핸들입니다. */
        GameObjectHandle getExit() const { return _exitName.empty() ? _destination : _resolvedExit; }
        /**
         * @brief @p from 에서 이 링크 너머의 @p target 까지의 길입니다. 곧게 본 자리가 경계를 넘지 않거나 곧장 가는 것보다 길면 nullopt 입니다.
         * @details 소리 · AI 시야가 문 너머를 같은 값으로 읽는다. 문의 열림(`getState`)은 보지 않는다 — `findShortestPath` 가 본다.
         */
        [[nodiscard]] optional<Path> findPath( const float3& from, const float3& target ) const;
        /** @brief `isCrossing` 의 링크 로컬 판정입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isCrossingLocal( SceneLinkBoundary boundary, const float3& halfExtents, const float3& previous, const float3& current );
        /** @brief 경계를 넘는 선분이면 넘는 자리의 비율(0 = @p previous, 1 = @p current)입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static optional<float32> findCrossingLocal( SceneLinkBoundary boundary, const float3& halfExtents, const float3& previous, const float3& current );

    private:
        static constexpr float32 kBoundaryTolerance = 0.01f; ///< 문틀 · 바닥에 발이 닿은 자리도 안으로 친다(m)

        PROPERTY( Category = "Link", DisplayName = "Destination", Tooltip = "Exit object; its Scene Link pose (or its transform) is the exit" )
        GameObjectHandle _destination{};
        PROPERTY( Category = "Link", DisplayName = "Half Extents", Tooltip = "Half size in link space (a rectangle uses X and Y)", Units = m, Meta = "Shape=Box" )
        float3 _halfExtents{ 1.0f, 1.5f, 1.0f };
        PROPERTY( Category = "Link", DisplayName = "Boundary", Tooltip = "Rectangle door (cross front to back) or closed box (cross in or out)" )
        SceneLinkBoundary _boundary{ SceneLinkBoundary::Rectangle };
        PROPERTY( Category = "Link", DisplayName = "Transition", Tooltip = "Seamless keeps both sides running; Loading builds the other side after crossing and unloads this one" )
        SceneLinkTransition _transition{ SceneLinkTransition::Seamless };

        PROPERTY( Category = "World", DisplayName = "World Name", Tooltip = "Sub-level name of the world behind the link (empty = base scene)" )
        string _worldName{};
        PROPERTY( Category = "World", DisplayName = "World Scene", Tooltip = "Scene loaded as that sub-level (empty = the exit is already in the scene)" )
        DataPath _worldScene;
        PROPERTY( Category = "World", DisplayName = "World Position", Tooltip = "Where the sub-level is placed (absolute, meters)", Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _worldPosition{};
        PROPERTY( Category = "World", DisplayName = "World Rotation", Tooltip = "Rotation of the placed sub-level (radians)", Units = rad, Meta = "Shape=None" )
        float3 _worldRotation{};
        PROPERTY( Category = "World", DisplayName = "Exit Name", Tooltip = "Exit object name inside that world; used instead of Destination" )
        string _exitName{};
        PROPERTY( Category = "World", DisplayName = "World Time Scale", Tooltip = "Clock speed of the world behind the link, relative to the world this link is in (0 = frozen)", Min = 0.0 )
        float32 _worldTimeScale{ 1.0f };

        PROPERTY( Category = "Preload", DisplayName = "Preload Distance", Tooltip = "The other side is read when a significance source comes this close", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _preloadDistance{ 30.0f };
        PROPERTY( Category = "Preload", DisplayName = "Open Distance", Tooltip = "The other side is built when a source comes this close", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _openDistance{ 20.0f };
        PROPERTY( Category = "Preload", DisplayName = "Release Distance", Tooltip = "The other side is unloaded when every source is farther than this", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _releaseDistance{ 45.0f };
        PROPERTY( Category = "Preload", DisplayName = "Streaming Radius", Tooltip = "Cells around the exit that must be loaded (0 = the exit needs no cell streaming)", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _streamingRadius{ 0.0f };
        PROPERTY( Category = "Preload", DisplayName = "Streaming Priority", Tooltip = "Load order of the exit cells (0 lowest .. 4 highest)", Min = 0, Max = 4 )
        int32 _streamingPriority{ 3 };
        PROPERTY( Category = "Preload", DisplayName = "Exit Position", Tooltip = "Where to stream before the exit object is loaded (absolute, meters)", Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _exitPosition{};

        PROPERTY( RuntimeState, Category = "Preload", DisplayName = "Preload Signal", Tooltip = "Runtime: the game asked to read the other side" )
        uint8 _bPreloadSignal : 1;
        PROPERTY( Category = "Link", DisplayName = "See Through", Tooltip = "Show the other side on the link view before crossing; off keeps the view screen hidden" )
        uint8 _bSeeThrough : 1;

        PROPERTY( RuntimeState, ReadOnly )
        SceneLinkState _state{ SceneLinkState::Closed }; ///< 지난 갱신의 값을 다음 요청(이력 구간)과 넘기 판정이 읽는다
        PROPERTY( RuntimeState )
        GameObjectHandle _resolvedExit{};
        PROPERTY( RuntimeState )
        vector<SceneLinkPendingTraveler> _listPending{}; ///< 프레임을 넘는 대기열. 세이브 · 롤백에도 남아야 건너던 몸을 잊지 않는다
    };
} // namespace sw
