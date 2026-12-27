/**
 * @file HideSeekComponent.h
 * @brief 숨바꼭질 판 하나입니다. 소유자 둘레의 참가자 · 미끼 · 벽(태그)으로 `HideSeekState` 를 라운드마다 흘립니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeek/HideSeekState.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeek/HideSeekUserMap.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class HideSeekViewComponent;
    struct LocalStoreCompletion;

    /**
     * @class HideSeekComponent
     * @brief 술래 편은 `_catchRadius` 안의 참가자를 잡고(잡힌 사람도 술래가 된다), 미끼를 건드리면 한 번씩 시간 벌점을 받습니다.
     * @details `HideSeekViewComponent` 를 단 참가자는 폰 버튼으로 색을 따서 몸에 칠하고, 자세를 고정하고, 휘파람을 불고, 복제와 소품을 세웁니다.
     *          자세를 고정한 채 몸 색이 둘레 벽과 맞으면 잡히는 반지름이 `_blendScale` 배로 줄어듭니다.
     *          남의 오브젝트를 읽으므로 셈은 틱 뒤 게임 스레드에서 고정 걸음마다 합니다.
     */
    REFLECT( Category = "Match", DisplayName = "Hide And Seek", Tooltip = "Seekers catch hiders, caught hiders join them, wrong picks cost time" )
    class SW_GAME_API HideSeekComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HideSeekComponent );

        static constexpr Duration kTickInterval      = kFixedStepTickInterval;
        static constexpr utf8     kSaveMapButton[]   = "HS.SaveMap"; ///< 호스트만 누르는 버튼(아래도). 네트워크 판은 원격 입력에서 이 이름의 비트를 뺀다
        static constexpr utf8     kLoadMapButton[]   = "HS.LoadMap";
        static constexpr utf8     kCloneObjectName[] = "HideSeekClone";

        explicit HideSeekComponent( GameObject& owner );
        ~HideSeekComponent() override = default;

        void onTick( TickContext& context ) override;
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 쌓인 걸음만큼 판을 흘립니다. 게임 스레드, 틱 밖(프레임 시스템이 부른다). */
        void advancePending( GameObjectManager& manager );

        FUNCTION( Watch = "HideSeek.Placed", Tooltip = "Placed props of the match on target" )
        int32 getPlacedCount() const { return static_cast<int32>( _listPlaced.size() ); }
        FUNCTION( Watch = "HideSeek.Saved", Clock = Wall, Tooltip = "Props written by the last finished user map save of the match on target" )
        int32 getSavedCount() const { return _savedCount; }
        /** @brief 잡혀 술래가 된 사람을 포함한 술래 수입니다. */
        int32 getSeekerCount() const { return _seekerCount; }
        /** @brief 이긴 편(`HideSeekState::kSeekerTeam` · `kHiderTeam`)입니다. 판이 안 끝났으면 `kNoTeam` 입니다. */
        int32 getWinner() const { return _winner; }

    private:
        friend class HideSeekNetSessionComponent;
        friend struct HideSeekTestAccess;

        void queueStep() { ++_pendingStepCount; }
        bool isSeeker( uint64 objectID ) const;
        /** @brief 술래 편 누군가의 @p radius 안이면 true 입니다. */
        bool isNearSeeker( const GameObject& target, float32 radius ) const;
        /** @brief 색이 가장 가까운 벽 색과 맞으면 true 입니다. 색이나 둘레 벽이 없으면 false 입니다. */
        bool isColorMatched( const GameObject& object ) const;
        /** @brief `_pickRadius` 안에서 가장 가까운 벽의 색입니다. */
        optional<float3> findSurfaceColor( const GameObject& object ) const;

        /** @brief 이번 조종 틱에 눌린 버튼을 아바타에 적어 둡니다. 걸음이 없는 프레임의 입력을 잃지 않습니다. */
        void readInput( GameObjectManager& manager );
        /** @brief 적어 둔 버튼을 처리합니다. */
        void runActions( GameObjectManager& manager );
        /** @brief 한 걸음입니다. 잡기 · 벌점 · 끝 판정 차례입니다. */
        void advanceStep( GameObjectManager& manager );
        /** @brief 새 라운드를 열어 첫 술래를 세웁니다. */
        void startRound( GameObjectManager& manager );
        /** @brief 색 · 드러남 표시를 화면에 맞춥니다. */
        void applyLooks( GameObjectManager& manager );

        /** @brief 자세 @p pose 를 고정합니다. 0 은 풉니다. */
        static void lockPose( GameObject& player, HideSeekViewComponent& avatar, int32 pose );
        /** @brief 잡힌 사람 · 새 라운드의 자세와 복제를 거둡니다. */
        static void releaseHider( GameObjectManager& manager, GameObject& player, HideSeekViewComponent& avatar );
        void        spawnClone( GameObjectManager& manager, GameObject& hider, HideSeekViewComponent& avatar );
        /** @brief 술래가 건드린 복제는 주인을 잡힌 것으로 칩니다. */
        void catchCloneHits( GameObjectManager& manager );
        void placeProp( GameObjectManager& manager, const float3& position, const float3& color );

        void saveUserMap( GameObjectManager& manager );
        void loadUserMap();
        /** @brief 읽어 둔 사용자 맵이 있으면 놓은 소품을 그것으로 바꿉니다. */
        void applyUserMap( GameObjectManager& manager );
        void onUserMapWritten( const LocalStoreCompletion& completion );
        void onUserMapRead( const LocalStoreCompletion& completion );

    private:
        PROPERTY( Category = "Hide And Seek", DisplayName = "Player Tags" )
        TagContainer _playerTags{};
        PROPERTY( Category = "Hide And Seek", DisplayName = "Decoy Tags", Tooltip = "Props that cost the seekers time when picked" )
        TagContainer _decoyTags{};
        PROPERTY( Category = "Hide And Seek", DisplayName = "Surface Tags", Tooltip = "Walls and floors the eyedropper reads colors from" )
        TagContainer _surfaceTags{};
        PROPERTY( Category = "Hide And Seek", DisplayName = "Arena Radius", Min = 0.0, Units = m )
        float32 _arenaRadius{ 30.0f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Catch Radius", Min = 0.0, Units = m )
        float32 _catchRadius{ 1.5f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Pick Radius", Min = 0.0, Units = m, Tooltip = "Reach of the eyedropper and of the camouflage check" )
        float32 _pickRadius{ 4.0f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Color Tolerance", Min = 0.0, Max = 1.0, Tooltip = "Largest channel difference that still blends in" )
        float32 _matchTolerance{ 0.1f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Brush Radius", Min = 0.01, Max = 0.5, Tooltip = "Brush size on the body in canvas units" )
        float32 _brushRadius{ 0.12f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Blend Scale", Min = 0.0, Max = 1.0, Tooltip = "Catch radius multiplier of a blended hider or clone" )
        float32 _blendScale{ 0.4f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Hide Time", Min = 0.0, Units = s, Tooltip = "Head start of the hiders; no catching and no seek time" )
        Duration _hideTime{};
        PROPERTY( Category = "Hide And Seek", DisplayName = "Seek Time", Min = 0.01, Units = s )
        Duration _seekTime{ Duration::fromSeconds( 120 ) };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Wrong Penalty", Min = 0.0, Units = s )
        Duration _wrongPenalty{ Duration::fromSeconds( 10 ) };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Whistle Interval", Min = 0.0, Units = s, Tooltip = "Quiet hiders whistle on their own after this; 0 never" )
        Duration _whistleInterval{ Duration::fromSeconds( 45 ) };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Reveal Time", Min = 0.0, Units = s, Tooltip = "How long a whistle shows the hider" )
        Duration _revealTime{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Max Clone Count", Min = 0 )
        int32 _maxCloneCount{ 2 };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Clone Cooldown", Min = 0.0, Units = s )
        Duration _cloneCooldown{ Duration::fromSeconds( 30 ) };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Clone Prefab", Tooltip = "Body with a PaintColorComponent; empty: no clones" )
        AssetRef<PrefabAsset> _clonePrefab;
        PROPERTY( Category = "Hide And Seek", DisplayName = "Prop Prefab", Tooltip = "Decoy prop with a PaintColorComponent that players place; empty: no user map" )
        AssetRef<PrefabAsset> _propPrefab;
        PROPERTY( Category = "Hide And Seek", DisplayName = "Round Count", Min = 1 )
        int32 _roundCount{ 1 };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Intermission", Min = 0.0, Units = s )
        Duration _intermission{ Duration::fromSeconds( 5 ) };

        PROPERTY( RuntimeState )
        vector<uint64> _listSeeker{};
        PROPERTY( RuntimeState )
        vector<uint64> _listPickedDecoy{};
        PROPERTY( RuntimeState )
        vector<uint64> _listPlaced{};
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Round", Tooltip = "Runtime, from 0" )
        int32 _round{ 0 };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Winner", Tooltip = "Runtime, 0 seekers, 1 hiders, -1 none" )
        int32 _winner{ kNoTeam };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Seekers", Tooltip = "Runtime, seekers including caught hiders" )
        int32 _seekerCount{ 0 };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Wrong Picks", Tooltip = "Runtime, wrong picks this round" )
        int32 _wrongPickCount{ 0 };
        PROPERTY( RuntimeState )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _hideElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _restElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( RuntimeState )
        uint32 _inputTick{ 0 };
        PROPERTY( RuntimeState )
        int32 _savedCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _writingCount{ 0 };
        PROPERTY( Transient )
        vector<GameObject*> _listPlayer{};
        PROPERTY( Transient )
        vector<GameObject*> _listDecoy{};
        PROPERTY( Transient )
        vector<GameObject*> _listSurface{};

        // 저장소 읽기의 결과다. 시뮬레이션 상태가 아니라 되감아도 디스크 읽기는 되돌지 않으므로 싣지 않는다.
        PROPERTY( Transient )
        optional<HideSeekUserMap> _loadedMap{};
        Subscription              _mapReadRequest{};
        Subscription              _mapWriteRequest{};
    };
} // namespace sw
