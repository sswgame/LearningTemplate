/**
 * @file CameraManagerComponent.h
 * @brief 로컬 플레이어 하나의 "보는 카메라(뷰 타깃)" 를 블렌드로 바꾸는 컴포넌트입니다(언리얼 PlayerCameraManager `SetViewTargetWithBlend` ·
 *        Cinemachine Brain). 씬의 카메라는 용도(`CameraRole`: 플레이어 시점, 보조, 캡처)별로 레지스트리(`CameraRegistry`)에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/SubscriptionList.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPoseBlender.h"
#include "Game/Framework/Runtime/Character/Camera/CameraShakeOffset.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CameraShakeRequest;

    class GameObjectManager;

    /**
     * @brief 곧 볼 시점(대기 뷰)입니다. 컷이나 뷰 타깃 전환 몇 초 전에 등록해, 그 시점에서 보일 것을 미리 준비하게 합니다.
     * @details 언리얼 Sequencer 의 preroll 과 스트리밍 소스(`AddViewLocation`)에 해당한다. 애니메이션 LOD 는 매니저가 프레임마다 그 카메라를 대기 뷰로 넣는다
     *          (`AnimationSubsystem::setPendingLODView`), 메시 LOD 도 같다(`MeshLODSubsystem::setPendingView`). 씬 · 지형 스트리밍은 뷰 목록의 대기 카메라
     *          (`GameObjectManager::setPendingViewCamera`)를 원점에 더한다. 나머지 듣는 쪽(밉 스트리밍, PSO 미리 만들기, 그림자 캐스케이드)은
     *          `registerPendingViewListener` 로 등록한다.
     */
    struct CameraPendingView
    {
        GameObjectHandle _camera{};             ///< 곧 볼 카메라 오브젝트
        float32          _secondsUntil{ 0.0f }; ///< 그 시점으로 바뀌기까지 남은 시간(초)
    };
} // namespace sw

namespace sw
{
    /** @brief 대기 뷰가 바뀌었을 때(등록 · 해제) 부르는 델리게이트입니다. 해제면 `_camera` 가 빈 핸들입니다. */
    SW_DECLARE_DELEGATE( void, OnCameraPendingViewDelegate, const CameraPendingView& view );

    /**
     * @class CameraManagerComponent
     * @brief 같은 오브젝트의 카메라(이 플레이어가 실제로 그리는 카메라)를 뷰 타깃 카메라의 포즈 · 렌즈로 두고, 뷰 타깃을 바꾸면 지금 화면에서
     *        새 타깃으로 블렌드합니다(`CameraPoseBlender`). 블렌드 도중 다시 바꾸면 그 순간의 섞인 포즈에서 이어 갑니다. 충격(`addImpulse`)은 마지막에 더합니다.
     * @details 뷰 타깃은 다른 오브젝트의 `CameraComponent` 입니다. 그 카메라는 자기 컴포넌트(디렉터, 리그, 1인칭)가 움직이고, 매니저는 읽기만 합니다.
     *          그래서 타깃 카메라는 보통 보조(`CameraRole::Custom`)라 직접 뽑히지 않고, 매니저의 카메라가 플레이어 시점(우선순위가 가장 높은
     *          `Game`)입니다. 틱(`PostUpdate`)이 미룬 계산은 카메라 시스템(`CameraSystem`)이 늦은 틱 뒤에, 같은 프레임에 타깃을 움직인 디렉터 다음에 푼다.
     *          블렌드 없는 전환 · 타깃 카메라의 컷은 이 카메라에 컷 표시를 넣습니다.
     */
    REFLECT( Category = "Camera", DisplayName = "Camera Manager", Tooltip = "Per-player view target with blends (SetViewTargetWithBlend)" )
    class SW_GAME_API CameraManagerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CameraManagerComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 뷰 타깃을 움직이는 디렉터 · 리그(PostPhysics 까지)의 틱 다음에 읽는다 — 디렉터가 미룬 계산은 카메라 시스템이 이 매니저보다 먼저 푼다.

        explicit CameraManagerComponent( GameObject& owner );
        ~CameraManagerComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 블렌드 포즈와 충격의 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 뷰 타깃을 @p blend 로 바꿉니다. 같은 타깃이면 아무것도 하지 않습니다. */
        void setViewTarget( const GameObjectHandle& target, const BlendCurveDef& blend );
        /** @brief 뷰 타깃을 기본 블렌드로 바꿉니다. */
        void                    setViewTarget( const GameObjectHandle& target ) { setViewTarget( target, _defaultBlend ); }
        const GameObjectHandle& getViewTarget() const { return _viewTarget; }
        /** @brief 역할이 @p role 인 켜진 카메라 중 지금 타깃 다음 것(등록 순서, 자기 카메라 제외)으로 바꿉니다. 바꾼 타깃을 돌려줍니다. */
        GameObjectHandle cycleViewTarget( CameraRole role );
        /** @brief 충격을 더합니다(원점과 형태). 충격을 받는 위치는 이 카메라입니다. */
        void addImpulse( const CameraImpulseDef& def, const float3& origin ) { _impulseListener.addImpulse( def, origin ); }
        /** @brief 화면이 지금 @p from 이라고 보고 뷰 타깃으로 @p blend 를 따라 섞습니다. 시네마틱 컷에서 게임 카메라로 돌아올 때 씁니다(언리얼 시퀀스 Blend Out). */
        void blendFromPose( const CameraPose& from, const BlendCurveDef& blend );

        /** @brief 곧 볼 시점(대기 뷰)을 적습니다. 앞 대기 뷰를 갈음하고, 돌려준 구독이 풀리면(예고한 쪽이 사라지거나 컷이 왔다) 지웁니다 — 이미 다른 쪽이 갈음했으면 아무것도 하지 않습니다. */
        [[nodiscard]] Subscription setPendingView( const CameraPendingView& view );
        bool                       hasPendingView() const { return _pendingView._camera.isValid(); }
        const CameraPendingView&   getPendingView() const { return _pendingView; }
        /** @brief 대기 뷰 카메라 오브젝트의 이름입니다. 대기 뷰가 없거나 그 오브젝트가 사라졌으면 `none` 입니다. */
        FUNCTION( Watch = "CameraManager.PendingCamera", Tooltip = "Name of the object the target's camera manager is about to look through; none without a pending view" )
        string describePendingCamera() const;
        /** @brief 대기 뷰가 바뀔 때 부를 델리게이트를 등록합니다. 돌려준 구독이 사라지면 뗍니다. */
        [[nodiscard]] Subscription registerPendingViewListener( const OnCameraPendingViewDelegate& delegate );

        FUNCTION( Watch = "CameraManager.Blending", Tooltip = "1 while the target's camera manager blends between views" )
        bool isBlending() const { return _blender.isBlending(); }
        /** @brief 지금 블렌드의 가중치(0 = 나가는 화면, 1 = 들어오는 화면)입니다. 블렌드 중이 아니면 1 입니다(컷씬 디버거가 실제 전환 진행량으로 보인다). */
        float32           getBlendWeight() const { return _blender.getWeight(); }
        const CameraPose& getPose() const { return _blender.getPose(); }
        uint32            getLocalPlayerIndex() const { return _localPlayerIndex; }

        /** @brief 매니저의 켜진 카메라 중 역할이 @p role 인 것들입니다(등록 순서). 용도별 목록을 얻는 함수입니다. */
        static void findCamerasByRole( const GameObjectManager& manager, CameraRole role, vector<CameraComponent*>& outListCamera );
        /** @brief 로컬 플레이어 @p playerIndex 의 매니저입니다. 없으면 nullptr 입니다. */
        static CameraManagerComponent* findForPlayer( const GameObjectManager& manager, uint32 playerIndex );
        /** @brief 어느 플레이어의 매니저든 @p object 를 뷰 타깃으로 보고 있으면 true 입니다. 화면 시점을 모는 디렉터가 Custom 카메라에 있을 때(뷰 타깃) 그것을 찾는 쪽(사진 모드)이 씁니다. */
        static bool isViewTarget( const GameObjectManager& manager, const GameObjectHandle& object );

        /** @brief 시간을 흘려 이번 포즈를 쓰도록 합니다(틱 안이면 카메라 시스템이 늦은 틱 뒤에 쓰고, 틱 밖이면 바로 쓴다). */
        void updateCamera( float32 deltaTime );
        /** @brief 틱 안에서 미룬 블렌드 · 쓰기가 있으면 합니다(`CameraSystem` 이 디렉터 다음에 부른다, 테스트도 부른다). */
        void resolvePendingCamera();

    protected:
        /** @brief 씬의 컴포넌트 레지스트리에 오르고 카메라 시스템(`CameraSystem`)을 붙입니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 레지스트리에서 내리고, 마지막 카메라 컴포넌트면 시스템을 뗍니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 블렌드 · 쓰기입니다(게임 스레드, 틱 밖). */
        void resolveCamera();
        /** @brief 대기 뷰의 카메라를 애니메이션 LOD · 메시 LOD 의 대기 뷰로 넣거나(있을 때) 지웁니다(틱 뒤 게임 스레드, `resolveCamera` 끝). */
        void updatePendingLODView();
        /** @brief 이 매니저가 넣은 애니메이션 · 메시 LOD 대기 뷰를 지웁니다. 넣지 않았으면 아무것도 하지 않습니다. */
        void clearPendingLODView();
        /** @brief 대기 뷰 @p id 의 구독이 풀렸습니다. 지금 것이면 지우고 알립니다. */
        void releasePendingView( uint64 id );
        /** @brief 핸들의 오브젝트에 있는 카메라입니다. 없거나 자기 오브젝트면 nullptr 입니다. */
        CameraComponent* findTargetCamera( const GameObjectHandle& target ) const;
        /** @brief 애니메이션 알림(`CameraShake` 처리기)이 카메라 충격을 요청했습니다. 충격으로 더합니다. */
        void onCameraShakeRequested( const CameraShakeRequest& request );

    private:
        PROPERTY( Category = "Camera", DisplayName = "View Target", Tooltip = "Object whose camera this player looks through" )
        GameObjectHandle _viewTarget{};
        PROPERTY( Category = "Camera", DisplayName = "Default Blend", Tooltip = "Blend used by setViewTarget without an explicit blend" )
        BlendCurveDef _defaultBlend{};
        PROPERTY( Category = "Camera", DisplayName = "Local Player", Tooltip = "Local player index this manager serves" )
        uint32 _localPlayerIndex{ 0 };
        PROPERTY( Category = "Camera", DisplayName = "Cycle Action", Tooltip = "InputMap action that cycles the view target through cameras of Cycle Role (empty: none)" )
        hashed_string _cycleAction{};
        PROPERTY( Category = "Camera", DisplayName = "Cycle Role", Tooltip = "Role of the cameras the cycle key steps through" )
        CameraRole _cycleRole{ CameraRole::Custom };

        PROPERTY( Transient )
        GameObjectHandle _previousTarget; ///< 살아 있는 나가는 쪽(블렌드가 없던 때 바꿨을 때)
        PROPERTY( Transient )
        CameraPendingView                                   _pendingView;
        MulticastDelegate<void( const CameraPendingView& )> _pendingViewMulticast;
        PROPERTY( Transient )
        uint64             _pendingViewID; ///< 지금 대기 뷰의 구독 id
        SubscriptionList<> _pendingViewSubscriptions;
        PROPERTY( Transient )
        CameraPoseBlender _blender;
        PROPERTY( Transient )
        CameraImpulseListener _impulseListener;
        Subscription          _shakeSubscription; ///< 알림의 카메라 흔들림 요청 구독(플레이 동안)
        PROPERTY( Transient )
        float32 _pendingDeltaTime;
        PROPERTY( Transient )
        uint8 _bResolvePending : 1; ///< 틱 안에서 계산을 미뤘다 — 카메라 시스템이 늦은 틱 뒤에 푼다. 런타임만 읽어 getter 가 없고 테스트는 반사 칸으로 읽는다
        PROPERTY( Transient )
        uint8 _bPendingLODViewSet : 1; ///< 애니메이션 · 메시 LOD 의 대기 뷰를 이 매니저가 넣었다(지울 때 남이 넣은 것을 건드리지 않는다)
    };
} // namespace sw
