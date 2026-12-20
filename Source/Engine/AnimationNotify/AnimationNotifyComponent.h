/**
 * @file AnimationNotifyComponent.h
 * @brief 알림 디스패치입니다. 같은 오브젝트의 애니메이터(3D 스켈레탈, 2D 스프라이트)가 울린 알림을 알림 테이블(`*.notifies.xml`)의 처리기로 보냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/IAnimationNotifyListener.h"
#include "Engine/AnimationNotify/AnimationNotifyTable.h"
#include "Engine/Asset/AssetRef.h"
#include "Engine/Asset/Cache/AssetReloadWatch.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneTeleportCursor.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterRayHit;

    class AnimationNotifyComponent;

    /**
     * @struct AnimationNotifyAction
     * @brief 처리기가 한 일 하나의 기록입니다(진단, 테스트, 디버그 표시용이며 이번 디스패치의 것만 남습니다).
     */
    struct AnimationNotifyAction
    {
        hashed_string        _notify{};
        hashed_string        _handler{};
        hashed_string        _detail{}; ///< 처리기마다 다르다. 발소리는 바닥 재질, 소리는 경로, 판정은 맞은 히트 존이다.
        float3               _position{};
        uint64               _targetObjectID{ 0 }; ///< 맞힌 오브젝트(판정)이거나 스폰한 오브젝트다.
        AnimationNotifyPhase _phase{ AnimationNotifyPhase::Instant };
    };
} // namespace sw

namespace sw
{
    /**
     * @class AnimationNotifyListenerBinding
     * @brief 컴포넌트가 애니메이터에 노출하는 어댑터입니다(리플렉션 컴포넌트는 기반 클래스 하나만 둘 수 있으며, `SkeletalAnimatorClipSource` 와 같은 방식입니다).
     */
    class SW_API AnimationNotifyListenerBinding final : public IAnimationNotifyListener
    {
    public:
        explicit AnimationNotifyListenerBinding( AnimationNotifyComponent& owner );
        void onAnimationNotifiesFired( const AnimationNotifyFrame& frame ) override;
        bool hasNotify( const hashed_string& notify ) const override;
        bool processExternalNotify( const AnimationFiredNotify& fired ) override;

    private:
        AnimationNotifyComponent& _owner;
    };
} // namespace sw

namespace sw
{
    /**
     * @class AnimationNotifyComponent
     * @brief 같은 오브젝트의 애니메이터에 받는 쪽으로 붙어 알림을 처리기로 보냅니다(언리얼 AnimationNotify, AnimationNotifyState 의 디스패치와 유니티 Animation Event 의 수신자에 해당합니다).
     * @details - 한 번씩: 알림은 트랙의 의미(지나간 것을 정확히 한 번, 반복 경계 포함)대로 온다. 구간 알림은 시작, 프레임마다 틱, 끝 순서이고,
     *            클립이 재생에서 빠지면(상태 전이나 정지) 끝을 대신 낸다. 같은 구간은 열린 것이 하나뿐이다.
     *          - 스레드: 3D 는 애니메이션 시스템의 게임 스레드 마무리에서 바로 받고, 2D 는 스프라이트 틱(워커)에서 받아 틱 뒤 게임 스레드로 미뤄서 처리한다.
     *            처리기는 항상 게임 스레드에서 돈다(스폰, 물리 질의, 맞음 알림).
     *          - 차원: 같은 오브젝트에 `SkeletalMeshComponent` 가 있으면 3D 로, 없으면 2D 물리 씬에 묻는다.
     *          - 테이블은 공유 캐시(`SharedAssetCache<AnimationNotifyTable>`)에서 받는다. 파일을 고치면 열린 구간을 닫고 새 테이블로 이어 간다.
     */
    REFLECT( Category = "Animation", DisplayName = "Animation Notify", Tooltip = "Dispatches animation notifies to handlers named in a notify table (*.notifies.xml)" )
    class SW_API AnimationNotifyComponent : public Component
    {
        friend class AnimationNotifyListenerBinding;

    public:
        REFLECT_BODY();

        AnimationNotifyComponent();
        ~AnimationNotifyComponent() override;

        void onBeginPlay() override;
        /** @brief 풀 반환: 열린 구간 알림을 모두 닫고(끝 처리기를 부른다) 쌓인 알림 · 발 닿음 상태를 비웁니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;
        void                          onEndPlay() override;
        /** @brief 열린 구간의 지난 칼날 자리를 옮깁니다 — 옮기지 않으면 다음 판정이 옛 원점에서 새 원점까지 쓴다. */
        void onWorldOriginShifted( const float3& delta ) override;
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 알림 테이블 경로를 바꾸고 다시 받습니다. */
        void          setNotifyTablePath( string_view path );
        const string& getNotifyTablePath() const { return _notifyTablePath.path(); }
        /** @brief 테이블을 직접 정합니다(테스트와 절차 생성용이며 저장되지 않습니다). */
        void setNotifyTable( shared_ptr<const AnimationNotifyTable> table );
        /** @brief 지금 표입니다. 없으면 nullptr 입니다. */
        const AnimationNotifyTable* getNotifyTable() const { return _table.get(); }

        /** @brief 한 프레임의 알림을 처리합니다(게임 스레드). 애니메이터가 받는 쪽으로 부르고, 테스트가 직접 부를 수도 있습니다. */
        void processFrame( const AnimationNotifyFrame& frame );
        /**
         * @brief 애니메이터 밖의 타임라인(페어드 애니메이션 세션)이 낸 순간 알림 하나를 표의 처리기로 보냅니다(게임 스레드).
         * @details 열린 구간 · 처리 기록에는 손대지 않는다(기록은 덧붙인다). 구간 알림은 받지 않는다 — 구간의 끝을 낼 클립이 이 오브젝트의 재생 목록에 없다.
         * @return 표에 그 이름의 항목이 있어 처리기를 불렀으면 true, 표가 없거나 항목이 없으면 false 입니다(부르는 쪽이 시작 때 미리 검사한다).
         */
        bool processExternalNotify( const AnimationFiredNotify& fired );
        /** @brief 열린 구간을 모두 닫습니다(끝 처리기를 부릅니다). */
        void closeAllStates();
        /** @brief 열린 구간 수입니다. */
        uint32 getActiveStateCount() const { return static_cast<uint32>( _listActiveState.size() ); }
        /** @brief 마지막 처리에서 처리기가 한 일을 반환합니다(진단과 테스트용). */
        const vector<AnimationNotifyAction>& getActions() const { return _listAction; }

        // --- 처리기가 쓰는 함수 ---
        /** @brief 2D 물리 씬에 묻는지 반환합니다(같은 오브젝트에 스켈레탈 유닛이 없는 경우). */
        bool is2D() const;
        /** @brief 소켓(또는 본) 이름의 월드 변환입니다. 이름이 비었거나 없으면 오브젝트 루트이고 false 입니다. */
        [[nodiscard]] bool findSocketWorldTransform( const hashed_string& socketName, float4x4& outWorldTransform ) const;
        /** @brief 소켓의 월드 위치를 반환합니다. 빈 이름은 오브젝트 루트 위치이고, 이름이 있는데 찾지 못하면 오류를 남기고(`reportMissingSocket`) 루트 위치입니다. */
        float3 findSocketWorldPosition( const hashed_string& socketName ) const;
        /** @brief 테이블이 적은 소켓 @p socketName 이 이 오브젝트(소켓 테이블 · 스켈레톤)에 없다고 알립니다(이름마다 한 번). 빈 이름은 루트를 뜻하므로 알리지 않습니다. */
        void reportMissingSocket( const hashed_string& socketName ) const;
        /**
         * @brief 이 오브젝트의 바디를 모두 건너뛰고 @p from → @p to 를 쏩니다(차원에 맞는 씬). @p radius 가 0 보다 크면 구(원)를 쓸어 갑니다.
         * @return 맞은 것이 있으면 true 입니다.
         */
        bool castFromTo( const float3& from, const float3& to, float32 radius, uint32 layerMask, CharacterRayHit& outHit ) const;
        /** @brief 처리기가 한 일을 기록합니다. */
        void recordAction( const AnimationNotifyAction& action ) { _listAction.push_back( action ); }

    private:
        /** @brief 열린 구간 하나입니다. 테이블 항목은 복사해서 보관합니다(테이블이 제자리에서 다시 읽혀도 끝을 낼 수 있게 하려는 것입니다). */
        struct ActiveState
        {
            AnimationNotifyEntry      _entry;
            AnimationFiredNotify      _fired;
            AnimationNotifyStateData  _data;
            const IAnimationPlayable* _pSource{ nullptr };
            uint32                    _eventIndex{ 0 };
        };

        /** @brief 같은 오브젝트의 애니메이터에 받는 쪽으로 붙습니다. */
        void linkToAnimator();
        /** @brief 붙었던 애니메이터에서 뗍니다. */
        void unlinkFromAnimator();
        /** @brief 테이블을 (다시) 받습니다. */
        void loadNotifyTable();
        /** @brief 2D 에서 워커가 받은 프레임을 복사해 두고, 틱 뒤에 처리하도록 예약합니다. */
        void deferFrame( const AnimationNotifyFrame& frame );
        /** @brief 베껴 둔 프레임을 처리합니다(게임 스레드). */
        void processPendingFrame();
        /** @brief 구간 하나를 닫고 목록에서 뺍니다. */
        void endState( size_t stateIndex, const AnimationFiredNotify* pEndFired, float32 deltaSeconds );
        /** @brief @p fired 와 같은 출처 · 이벤트로 열린 구간의 자리입니다. 없으면 nullopt 입니다. */
        optional<size_t> findActiveState( const AnimationFiredNotify& fired ) const;
        /** @brief 처리기 문맥을 만들어 부릅니다. */
        void callHandler( const AnimationNotifyEntry& entry, const AnimationFiredNotify& fired, AnimationNotifyStateData* pState, AnimationNotifyPhase phase, bool bTick, float32 deltaSeconds );
        /** @brief 테이블 항목을 반환합니다(테이블이 없으면 nullptr 입니다). */
        const AnimationNotifyEntry* findEntry( const hashed_string& notify ) const;
        /** @brief 테이블의 `<FootContact>` 마다 발 본 높이로 닿음을 감지하고, 닿은 발의 알림을 처리기로 보냅니다(3D 만). */
        void processFootContacts( float32 deltaSeconds );
        /** @brief 테이블의 발 닿음 본을 같은 오브젝트 유닛의 본 LOD 핵심 본으로 알립니다 — 빠지면 발이 레퍼런스 포즈로 굳어 발소리가 나지 않는다. */
        void registerFootBones();
        /** @brief 테이블에 소켓으로 맞히는 처리기(`needsBonesWhenNotRendered`, `HitWindow`)가 있으면 유닛이 화면 밖에서도 본을 갱신하는지 봅니다(아니면 로드 오류). */
        void validateBonesForHitDetection() const;

    private:
        PROPERTY( Category = "Animation", DisplayName = "Notify Table", Tooltip = "Notify name to handler table (*.notifies.xml)" )
        AssetRef<AnimationNotifyTable> _notifyTablePath;

        PROPERTY( Transient )
        AnimationNotifyListenerBinding       _binding;
        SharedAssetRef<AnimationNotifyTable> _table;
        PROPERTY( Transient )
        vector<ActiveState> _listActiveState;
        PROPERTY( Transient )
        vector<AnimationNotifyAction> _listAction;
        PROPERTY( Transient )
        vector<AnimationFiredNotify> _listPendingFired; ///< 2D 에서 워커가 복사한 이번 틱의 알림이다.
        PROPERTY( Transient )
        vector<const IAnimationPlayable*> _listPendingActive; ///< 2D 에서 워커가 복사한 재생 중인 항목이다.
        PROPERTY( Transient )
        vector<AnimationFootContactTracker> _listFootContact;   ///< 테이블의 `<FootContact>` 와 인덱스가 같은 발 상태다.
        const AnimationNotifyTable*         _pFootContactTable; ///< `_listFootContact` 를 만든 테이블이다. 바뀌면 상태를 새로 만든다.
        PROPERTY( Transient )
        ComponentHandle _animator; ///< 받는 쪽으로 붙은 애니메이터(스켈레탈 또는 스프라이트)
        PROPERTY( Transient )
        SceneTeleportCursor _teleport; ///< 순간이동하면 열린 칼 궤적의 지난 자리를 잊는다
        PROPERTY( Transient )
        float32 _pendingDeltaSeconds; ///< 2D 에서 복사한 프레임의 이동 구간이다.
        PROPERTY( Transient )
        AssetReloadWatch<AnimationNotifyTable> _tableReload;
        Subscription                           _boneRequirement; ///< 발 닿음 본을 유닛 본 LOD 의 핵심 본으로 지키는 구독(`registerFootBones`)
        PROPERTY( Transient )
        uint8 _bPendingFrame; ///< 2D: 처리를 기다리는 프레임이 있다
        PROPERTY( Transient )
        uint8 _bPendingRestarted; ///< 2D: 베낀 프레임 중 재생할 것이 바뀐 것이 있었다
    };
} // namespace sw
