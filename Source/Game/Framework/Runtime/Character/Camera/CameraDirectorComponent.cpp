#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraSystem.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraCollisionProbe.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct CameraDirectorComponentInternal
        {
            /** @brief 덮어쓴 시점 프리셋의 id 입니다. 카탈로그에 없으므로 저장하면 고정 포즈로 돌아온다. */
            static constexpr const utf8* kOverridePresetID = "__viewOverride";
            /** @brief 덮어쓴 원근 시점의 가까운 면(m)입니다. 탑승 카메라가 바로 앞 레일을 자르지 않게 짧게 둔다. */
            static constexpr float32 kOverrideNearPlane = 0.1f;
            /** @brief 땅 고르기 광선의 길이를 먼 면의 몇 배까지 볼지입니다. 직교 시점은 카메라가 땅에서 멀리 떨어져 있어 먼 면보다 길게 본다. */
            static constexpr float32 kGroundRayFarPlaneScale = 3.0f;

            /** @brief 감시 값에 보일 프리셋 id 입니다. 비었으면 "none" 입니다. */
            static string describePresetID( const hashed_string& id ) { return id.empty() ? string( "none" ) : string( id.c_str() ); }

            /** @brief 오브젝트의 월드 자리와 보는 쪽(요 · 피치)입니다. 씬 컴포넌트가 없으면 false 입니다. */
            [[nodiscard]] static bool tryGetFacing( const GameObject& object, float3& outPosition, float32& outYaw, float32& outPitch )
            {
                const SceneComponent* pScene = object.getComponent<SceneComponent>();
                if ( pScene == nullptr )
                    return false;
                const float4x4 world  = pScene->getWorldMatrix();
                const float2   angles = CameraModeState::computeLookAngles( float3::Zero, float3::transformVector( float3::Forward, world ) ); // 앞이 0 이면 (0, 0)
                outPosition           = world.getTranslation();
                outYaw                = angles._x;
                outPitch              = angles._y;
                return true;
            }

            /** @brief 리그가 읽을 실제 입력입니다. 리플레이를 트는 동안 · 매니저 밖이면 nullptr 이라 재생 화면이 기록과 같다(`ControlSystem::findLiveInput`). */
            static const InputSubsystem* findLiveInput( const Component& rig )
            {
                const GameObjectManager* const pManager = rig.findManager();
                return pManager != nullptr ? ControlSystem::findLiveInput( *pManager ) : nullptr;
            }

            /**
             * @brief 가린 물체 @p root 와 그 자식 계층의 오브젝트를 @p inoutList 뒤에 더합니다. 이미 든 오브젝트(다른 가린 물체의 계층)는 그 아래까지 건너뛴다.
             * @details 물체 집합이 바뀔 때만 부른다. 들어온 뒤에 붙은 자식은 집합이 다시 바뀔 때까지 흐리지 않는다.
             */
            static void appendOccluderHierarchy( const GameObject& root, vector<CameraDirectorComponent::Occluder>& inoutList )
            {
                vector<const GameObject*> listPending;
                vector<GameObject*>       listChild;
                listPending.push_back( &root );
                while ( listPending.empty() == false )
                {
                    const GameObject* pObject = listPending.back();
                    listPending.pop_back();
                    const uint64 objectID = pObject->getObjectID();
                    if ( VectorUtil::containsBy<&CameraDirectorComponent::Occluder::_objectID>( inoutList, objectID ) )
                        continue;
                    inoutList.push_back( CameraDirectorComponent::Occluder{ root.getObjectID(), objectID } );
                    pObject->getChildren( listChild );
                    for ( const GameObject* pChild : listChild )
                    {
                        listPending.push_back( pChild );
                    }
                }
            }
        };

        /** @brief 켠 프리셋과 블렌드 스택을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
        const StatefulComponentAutoRegister<CameraDirectorComponent> s_cameraDirectorComponentStateRegistration{ "CameraDirectorComponent" };
    } // namespace

    CameraDirectorComponent::CameraDirectorComponent( GameObject& owner )
        : Component{ owner }
        , _photoHiddenUILayers{ EnumUtil::setFlag( EnumUtil::setFlag( UILayerMask::HUD, UILayerMask::GameMenu ), UILayerMask::Overlay ) }
        , _overrideDef{}
        , _presetBeforeOverride{}
        , _viewRequest{}
        , _photoMode{}
        , _photoControls{}
        , _photoPause{}
        , _photoLayerHide{}
        , _photoCut{}
        , _pCatalog{ make_shared<CameraPresetCatalog>() }
        , _director{}
        , _channelImpulse{}
        , _shakeSubscription{}
        , _restore{}
        , _pExternalProbe{ nullptr }
        , _pSceneProbe{}
        , _occlusionFader{}
        , _listOccluderID{}
        , _listOccluderObject{}
        , _occluderObjectVersion{ 0 }
        , _listNearFadeObject{}
        , _inputCheckedPresetID{}
        , _contextPreset{}
        , _listContextHold{}
        , _listHeldContext{}
        , _listActiveContext{}
        , _headHiddenTarget{}
        , _teleportTarget{}
        , _targetTeleport{}
        , _pendingDeltaTime{ 0.0f }
        , _bReadInput{ SW_TRUE }
        , _bViewRequested{ SW_FALSE }
        , _bViewOverride{ SW_FALSE }
        , _bPhotoModeCut{ SW_FALSE }
        , _bResolvePending{ SW_FALSE }
    {
    }

    CameraDirectorComponent::~CameraDirectorComponent() = default;

    void CameraDirectorComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<CameraSystem>();
    }

    CameraDirectorComponent* CameraDirectorComponent::findOnObject( GameObjectManager& manager, const GameObjectHandle& rig )
    {
        GameObject* const pObject = rig.isValid() ? manager.resolveGameObject( rig ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<CameraDirectorComponent>() : nullptr;
    }

    CameraDirectorComponent* CameraDirectorComponent::findViewDirector( const GameObjectManager& manager, uint32 playerIndex )
    {
        // 분할 화면은 플레이어마다 카메라 매니저의 뷰 타깃이 그 플레이어의 디렉터다. 디렉터가 둘이어도 중복이 아니다.
        const CameraManagerComponent* const pCameraManager = CameraManagerComponent::findForPlayer( manager, playerIndex );
        const GameObject* const             pViewTarget    = pCameraManager != nullptr ? manager.resolveGameObject( pCameraManager->getViewTarget() ) : nullptr;
        CameraDirectorComponent* const      pTargeted      = pViewTarget != nullptr ? pViewTarget->getComponent<CameraDirectorComponent>() : nullptr;
        if ( pTargeted != nullptr || playerIndex != 0 )
            return pTargeted;
        return manager.getComponentRegistry().findUnique<CameraDirectorComponent>( [&manager]( const CameraDirectorComponent& director )
        { return director.isViewDirector( manager ); } );
    }

    bool CameraDirectorComponent::isViewDirector( const GameObjectManager& manager ) const
    {
        const CameraComponent* const pCamera = getOwner().getComponent<CameraComponent>();
        return pCamera != nullptr && ( pCamera->getRole() == CameraRole::Game || CameraManagerComponent::isViewTarget( manager, getOwner().getHandle() ) );
    }

    bool CameraDirectorComponent::isFollowing( GameObjectHandle object ) const
    {
        return _target == object || VectorUtil::contains( _listGroupTarget, object );
    }

    optional<bool> CameraDirectorComponent::findViewDirectorPhotoMode()
    {
        const GameObjectManager* const       pManager  = engine::ActiveSceneUtil::findActiveObjectManager();
        const CameraDirectorComponent* const pDirector = pManager != nullptr ? findViewDirector( *pManager ) : nullptr;
        if ( pDirector == nullptr )
            return nullopt;
        return pDirector->isInPhotoMode();
    }

    string CameraDirectorComponent::describeActivePreset() const
    {
        return CameraDirectorComponentInternal::describePresetID( getActivePresetID() );
    }

    string CameraDirectorComponent::describeSelectedPreset() const
    {
        return CameraDirectorComponentInternal::describePresetID( _selectedPreset );
    }

    float32 CameraDirectorComponent::getFieldOfViewDegrees() const
    {
        return MathUtil::toDegree( getPose()._fieldOfViewY );
    }

    uint32 CameraDirectorComponent::countFadedOccluders() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _occlusionFader.getOccluders(), []( const CameraOcclusionFader::Occluder& occluder )
        { return occluder._opacity < 1.0f; } ) );
    }

    float32 CameraDirectorComponent::findLowestOccluderOpacity() const
    {
        float32 opacity = 1.0f;
        for ( const CameraOcclusionFader::Occluder& occluder : _occlusionFader.getOccluders() )
        {
            opacity = MathUtil::min( opacity, occluder._opacity );
        }
        return opacity;
    }

    optional<float32> CameraDirectorComponent::findTargetDistance() const
    {
        const GameObject* const     pTarget = findTarget();
        const SceneComponent* const pScene  = pTarget != nullptr ? pTarget->getComponent<SceneComponent>() : nullptr;
        if ( pScene == nullptr )
            return nullopt;
        return ( getPose()._position - pScene->getWorldMatrix().getTranslation() ).getLength();
    }

    optional<float32> CameraDirectorComponent::findOcclusionHoleRadius() const
    {
        const CameraComponent* const pCamera = getOwner().getComponent<CameraComponent>();
        if ( pCamera == nullptr )
            return nullopt;
        return pCamera->getOcclusionHole()._z;
    }

    void CameraDirectorComponent::onUnregister( GameObjectManager& manager )
    {
        // 켠 채 사라지면 정지 요청이 남아 게임이 영영 멈춘다. 내려가는 중이라 카메라에는 쓰지 않고 요청만 푼다.
        if ( _photoMode.isActive() )
        {
            _photoMode.end();
            _photoControls.stop();
            _photoPause.reset();
            _photoLayerHide.reset();
            _photoCut.reset();
        }
        manager.releaseFrameSystem<CameraSystem>();
        Component::onUnregister( manager );
    }

    void CameraDirectorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            _shakeSubscription = pManager->getCameraRegistry().getShakeChannel().add(
                SW_DELEGATE_METHOD( CameraShakeRequestDelegate, &CameraDirectorComponent::onCameraShakeRequested, this ) );
        }
        if ( _catalogPath.empty() == false )
        {
            // 프리셋 표는 공유 캐시의 한 벌이다 — 같은 표를 쓰는 디렉터 · 에디터가 같은 객체를 읽고, 다시 읽은 판이 이 참조에 닿는다.
            SharedAssetRef<CameraPresetCatalog> pLoaded = SharedAssetCache<CameraPresetCatalog>::load( _catalogPath );
            if ( pLoaded == nullptr )
                SW_LOG_WARNING_ID( "CameraDirectorComponent.CameraPresetsDidNot", "Camera presets '%#' did not load", _catalogPath.c_str() );
            else
                _pCatalog = std::move( pLoaded );
        }
        if ( _pCatalog->getAll().empty() )
            return;
        // 저장한 상태(핫 리로드, 세이브)가 있으면 시작 프리셋 대신 그 스택에서 이어 간다. 카메라는 `onStateApplied` 가 맞춘다.
        if ( _restore.open( *this ) == GameStateInitResult::Restored )
            return;
        _director.setOneTakeBlend( _oneTakeBlend );
        const hashed_string startID = resolveStartPreset();
        if ( _director.activatePreset( *_pCatalog, startID ) == false )
            SW_LOG_ERROR_ID( "Camera.UnknownPreset", "Camera preset '%#' is not in '%#'", startID.c_str(), _catalogPath.c_str() );
        _selectedPreset = _director.getActivePresetID();
        _contextPreset  = _selectedPreset;
        updateCamera( 0.0f );
    }

    void CameraDirectorComponent::requestViewOverride( const CameraViewOverride& view )
    {
        _viewRequest    = view;
        _bViewRequested = true;
    }

    void CameraDirectorComponent::applyViewOverride( const CameraViewOverride& view )
    {
        _overrideDef._id                 = hashed_string( CameraDirectorComponentInternal::kOverridePresetID );
        _overrideDef._view._mode         = CameraPresetMode::Fixed;
        _overrideDef._view._aim          = CameraAimMode::Angles;
        _overrideDef._view._offset       = view._position;
        _overrideDef._view._pitch        = Radians::fromRadians( view._euler._x );
        _overrideDef._view._yaw          = Radians::fromRadians( view._euler._y );
        _overrideDef._lens._fieldOfViewY = Radians::fromRadians( view._fieldOfViewY );
        _overrideDef._lens._nearPlane    = CameraDirectorComponentInternal::kOverrideNearPlane;
        SW_ASSERT( view._farPlane >= CameraDirectorComponentInternal::kOverrideNearPlane * 2.0f ); // 호출부 속성(`Far Plane`)의 범위가 지킨다. 올려 맞추지 않는다
        _overrideDef._lens._farPlane      = view._farPlane;
        _overrideDef._lens._bOrthographic = SW_FALSE;
        // 덮어쓰는 동안에는 값만 바꾼다 — 매 프레임 블렌드를 새로 시작하면 영영 도착하지 못한다.
        if ( _bViewOverride )
        {
            _director.refreshActivePreset( _overrideDef );
            return;
        }
        _presetBeforeOverride = _director.getActivePresetID();
        _director.activatePreset( _overrideDef, _overrideBlend );
        _bViewOverride = true;
    }

    void CameraDirectorComponent::releaseViewOverride()
    {
        if ( _bViewOverride == false )
            return;
        _bViewOverride = false;
        if ( _director.activatePreset( *_pCatalog, _presetBeforeOverride, _overrideBlend ) == false )
            SW_LOG_WARNING_ID( "CameraDirectorComponent.CameraPresetReturnAfter", "Camera preset '%#' to return to after the view override is gone", _presetBeforeOverride.c_str() );
    }

    bool CameraDirectorComponent::enterPhotoMode()
    {
        if ( _photoMode.isActive() || _director.hasPose() == false )
            return false;
        // 조작 맵을 읽지 못하면 움직이지 못하는 포토 모드를 켜지 않는다(까닭은 조작이 남겼다).
        if ( _photoControls.start() == false )
        {
            SW_LOG_ERROR_ID( "CameraDirectorComponent.PhotoModeNoControls", "Photo mode was not entered: its controls could not start (see the error above)" );
            return false;
        }
        _photoMode.begin( _director.getPose() );
        _photoPause = GameInstanceSubsystem::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Player );
        // UI 는 이 컴포넌트가 모른다 — 숨길 레이어는 속성(데이터)이 정하고, 숨기는 일은 레이어 숨김 창구(`IUILayerVisibility`, 구현은 UI 시스템)가 한다. 창구가 없으면(전용 서버) 가릴 화면도 없다.
        IUILayerVisibility* pLayerVisibility = GameInstanceSubsystem::findSubsystem<IUILayerVisibility>();
        if ( pLayerVisibility != nullptr )
            _photoLayerHide = pLayerVisibility->addLayerHideRequest( _photoHiddenUILayers );
        // 시퀀스 컷 · 킬캠이 화면을 쥔 동안 켜면 멈춘 컷 화면만 보인다 — 주 화면의 카메라면 그 위에 컷 자리를 쥔다. 놓으면 아래 컷이 이어진다.
        GameObjectManager* pManager = findMutableManager();
        CameraComponent*   pCamera  = getOwner().getComponent<CameraComponent>();
        const bool         bCovered = pManager != nullptr && pCamera != nullptr && pManager->getCameraRegistry().getCutCamera() != nullptr;
        if ( bCovered && pCamera->getRenderOutput()._target == CameraOutputTarget::MainView )
            pManager->getCameraRegistry().setCutCamera( _photoCut, pCamera );
        _bPhotoModeCut = true;
        updateCamera( 0.0f );
        return true;
    }

    void CameraDirectorComponent::exitPhotoMode()
    {
        if ( _photoMode.isActive() == false )
            return;
        _photoMode.end();
        _photoControls.stop();
        _photoPause.reset();
        _photoLayerHide.reset();
        _photoCut.reset();
        _bPhotoModeCut = true;
        updateCamera( 0.0f );
    }

    void CameraDirectorComponent::setFocusPoint( const float3& point )
    {
        _focusPoint                         = point;
        _director.getModeState()._panOffset = float3{ 0.0f, 0.0f, 0.0f };
    }

    void CameraDirectorComponent::startWithPreset( const hashed_string& id )
    {
        _initialPreset = CatalogKey<CameraPresetDef>( id ); // 코드가 고른 프리셋(게임 모드의 시작 시점)
        if ( hasBegunPlay() == false )
            return;
        BlendCurveDef cut;
        cut._curve    = BlendCurve::Cut;
        cut._duration = Duration::zero();
        if ( _director.activatePreset( *_pCatalog, id, cut ) == false )
        {
            SW_LOG_WARNING_ID( "CameraDirectorComponent.CameraPresetNot", "Camera preset '%#' is not in '%#'", id.c_str(), _catalogPath.c_str() );
            return;
        }
        _selectedPreset = id;
        _contextPreset  = id;
    }

    bool CameraDirectorComponent::tryGetGroundPoint( const float2& mouseNormalized, float32 groundHeight, float3& outPoint ) const
    {
        if ( _director.hasPose() == false )
            return false;
        const CameraComponent* pCamera     = getOwner().getComponent<CameraComponent>();
        const float32          aspectRatio = pCamera != nullptr ? CameraPose::computeAspectRatio( *pCamera ) : CameraTarget::kDefaultAspectRatio;
        const CameraPose&      pose        = _director.getPose();
        const Ray              ray         = CameraPose::computeScreenRay( pose, aspectRatio, mouseNormalized );
        float32                distance    = 0.0f;
        if ( Ray::intersectHorizontalPlane( ray, groundHeight, pose._farPlane * CameraDirectorComponentInternal::kGroundRayFarPlaneScale, distance ) == false )
            return false;
        outPoint = ray.getPoint( distance );
        return true;
    }

    void CameraDirectorComponent::serializeState( StateIO& io )
    {
        if ( io.isReading() && io.validate( _pCatalog != nullptr ) == false )
            return; // 카탈로그 전에는 프리셋을 찾을 수 없다. `_restore` 는 카탈로그를 읽은 뒤에 연다
        // 고른 프리셋과 켜진 상황은 카메라 스택에서 되짚을 수 없다 — 상황(조준) 중에 뜬 스택의 활성 프리셋은 고른 것이 아니라 상황의 것이다.
        // 반사는 멤버에 바로 읽는다. 카탈로그에 없는 이름이나 스택을 못 읽으면 거절하고 OR_REVERT 가 앞 상태로 되돌린다.
        io.reflected( *this );
        io.validate( io.isWriting() || _selectedPreset.empty() || _pCatalog->find( _selectedPreset ) != nullptr );
        for ( const hashed_string& context : _listContext )
        {
            io.validate( io.isWriting() || _pCatalog->findContext( context ) != nullptr );
        }
        if ( io.isOk() == false )
            return;
        // 디렉터 스택은 카탈로그를 받는 손 본문이다(`CameraDirector::serializeState( io, pCatalog )` — 반사 칸이 인자를 받지 못한다).
        _director.serializeState( io, io.isReading() ? _pCatalog.get() : nullptr );
        if ( io.isWriting() || io.isOk() == false )
            return;
        _contextPreset = _director.getActivePresetID();
    }

    void CameraDirectorComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored )
            updateCamera( 0.0f );
    }

    void CameraDirectorComponent::onEndPlay()
    {
        _restore.close();
        setHeadHiddenTarget( GameObjectHandle{} );
        releaseOcclusion();
        _shakeSubscription.reset();
        _channelImpulse.clear();
        Component::onEndPlay();
    }

    void CameraDirectorComponent::onCameraShakeRequested( const CameraShakeRequest& request )
    {
        _channelImpulse.addRequest( request );
    }

    hashed_string CameraDirectorComponent::resolveStartPreset() const
    {
        // 순환 액션이 있는 디렉터만 플레이어가 고른 시점을 따른다(감시 카메라 · 전략 시점은 고르지 않는다). 다른 게임 · 장면의 카탈로그에 없는 값이면 장면의 시작 프리셋이다.
        if ( _cycleAction.empty() == false )
        {
            const hashed_string chosen  = CameraUserSettings::readChosenPreset();
            const bool          bUsable = chosen.empty() == false && _pCatalog->find( chosen ) != nullptr && _pCatalog->isContextPreset( chosen ) == false;
            if ( bUsable )
                return chosen;
        }
        return _initialPreset.empty() ? _pCatalog->getAll().front()._id : _initialPreset.key();
    }

    void CameraDirectorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bViewRequested == false )
            releaseViewOverride(); // 덮은 쪽이 이번 틱까지 다시 묻지 않았다 — 풀기를 그쪽에 맡기지 않는다
        updateCamera( context.getDeltaTime().count() );
        _bViewRequested = false;
    }

    bool CameraDirectorComponent::activatePreset( const hashed_string& id )
    {
        return _director.activatePreset( *_pCatalog, id );
    }

    hashed_string CameraDirectorComponent::activateNextPreset()
    {
        const vector<CameraPresetDef>& listPreset = _pCatalog->getAll();
        const size_t                   count      = listPreset.size();
        const size_t                   fromIndex  = VectorUtil::findIndexBy<&CameraPresetDef::_id>( listPreset, _selectedPreset ).value_or( count - 1 ); // 선택이 없으면 처음부터
        for ( size_t step = 1; step <= count; ++step )
        {
            const hashed_string& candidate = listPreset[( fromIndex + step ) % count]._id;
            if ( _pCatalog->isContextPreset( candidate ) )
                continue;
            _selectedPreset = candidate;
            _contextPreset  = hashed_string{}; // 상황이 같아도 새 선택으로 다시 푼다
            refreshContextPreset();
            return candidate;
        }
        return hashed_string{};
    }

    bool CameraDirectorComponent::setContext( const hashed_string& name, bool bActive )
    {
        if ( isKnownContext( name ) == false )
            return false;
        const bool bWasActive = VectorUtil::contains( _listContext, name );
        if ( bActive == bWasActive )
            return true;
        if ( bActive )
            _listContext.push_back( name );
        else
            VectorUtil::removeSingle( _listContext, name );
        refreshContextPreset();
        return true;
    }

    bool CameraDirectorComponent::isKnownContext( const hashed_string& name ) const
    {
        if ( _pCatalog->findContext( name ) != nullptr )
            return true;
        SW_LOG_ERROR_ID( "Camera.UnknownContext", "Camera context '%#' is not in '%#'", name.c_str(), _catalogPath.c_str() );
        return false;
    }

    void CameraDirectorComponent::holdContext( const ComponentHandle& source, const hashed_string& name )
    {
        const ContextHold      hold{ source, name };
        const optional<size_t> index = VectorUtil::findIndexBy<&ContextHold::_source>( _listContextHold, source );
        if ( index.has_value() && _listContextHold[*index]._name == name )
            return;
        (void)isKnownContext( name ); // 모르는 이름도 적어 둔다 — 붙든 쪽이 프레임마다 다시 불러도 오류는 한 번이다
        if ( index.has_value() )
            _listContextHold[*index] = hold;
        else
            _listContextHold.push_back( hold );
    }

    void CameraDirectorComponent::releaseContext( const ComponentHandle& source )
    {
        VectorUtil::removeSingleBy<&ContextHold::_source>( _listContextHold, source );
    }

    bool CameraDirectorComponent::isContextActive( const hashed_string& name ) const
    {
        const bool bHeldBySource = VectorUtil::containsBy<&ContextHold::_name>( _listContextHold, name );
        return bHeldBySource || VectorUtil::contains( _listContext, name ) || VectorUtil::contains( _listHeldContext, name );
    }

    void CameraDirectorComponent::collectContextInput()
    {
        _listHeldContext.clear();
        const InputSubsystem* pInput = _bReadInput ? CameraDirectorComponentInternal::findLiveInput( *this ) : nullptr;
        if ( pInput == nullptr )
            return;
        const GameInputView inputMap( pInput->getInputMap(), GameInstanceSubsystem::findSubsystem<IInputCaptureQuery>() ); // 메뉴가 먹은 입력은 조준을 켜지 않는다
        for ( const CameraPresetCatalog::ContextDef& context : _pCatalog->getContextList() )
        {
            if ( context._action.empty() == false && inputMap.isActionDown( context._action ) )
                _listHeldContext.push_back( context._name );
        }
    }

    void CameraDirectorComponent::refreshContextPreset()
    {
        // 덮어쓴 시점(탑승) · 포토 모드 동안은 그쪽이 화면을 쥔다 — 풀린 뒤 다음 변화에서 다시 푼다.
        const bool bViewHeld = _bViewOverride || _photoMode.isActive();
        if ( _selectedPreset.empty() || bViewHeld )
            return;
        _listActiveContext.assign( _listContext.begin(), _listContext.end() );
        _listActiveContext.insert( _listActiveContext.end(), _listHeldContext.begin(), _listHeldContext.end() );
        for ( const ContextHold& hold : _listContextHold )
        {
            _listActiveContext.push_back( hold._name );
        }
        const hashed_string target = _pCatalog->resolveContextPreset( _selectedPreset, _listActiveContext );
        if ( target == _contextPreset )
            return;
        _contextPreset = target;
        if ( target != _director.getActivePresetID() )
            (void)_director.activatePreset( *_pCatalog, target ); // 카탈로그 안의 id 다(읽을 때 대어 봤다)
    }

    void CameraDirectorComponent::updateCamera( float32 deltaTime )
    {
        if ( _bViewRequested )
            applyViewOverride( _viewRequest );
        if ( _director.hasActivePreset() == false )
            return;
        // 포토 모드는 게임이 멈춰도 움직이므로 실제 경과로 돌고, 게임 카메라에는 입력을 주지 않는다.
        if ( _photoMode.isActive() )
        {
            collectPhotoModeInput( GameInstanceSubsystem::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime().count() );
        }
        else
        {
            collectContextInput();
            refreshContextPreset();
            collectInput( deltaTime );
        }
        // 틱 중이면 카메라 시스템이 늦은 틱 뒤에 푼다 — 대상의 이번 프레임 자리는 틱이 끝나야 적용된다. 여러 번 불려도 시간은 모아 한 번 쓴다.
        _pendingDeltaTime += MathUtil::max( 0.0f, deltaTime );
        const GameObjectManager* pManager = findManager();
        if ( pManager != nullptr && pManager->isStructuralMutationFrozen() )
        {
            _bResolvePending = true;
            return;
        }
        resolveCamera();
    }

    void CameraDirectorComponent::resolvePendingCamera()
    {
        if ( _bResolvePending )
            resolveCamera();
    }

    void CameraDirectorComponent::collectInput( float32 deltaTime )
    {
        const InputSubsystem* pInput = _bReadInput ? CameraDirectorComponentInternal::findLiveInput( *this ) : nullptr;
        if ( pInput == nullptr )
            return;
        const GameInputView inputMap( pInput->getInputMap(), GameInstanceSubsystem::findSubsystem<IInputCaptureQuery>() ); // 메뉴가 먹은 입력과 모달 아래의 입력은 카메라가 보지 않는다
        if ( _cycleAction.empty() == false && inputMap.wasActionTriggered( _cycleAction ) )
        {
            const hashed_string nextID = activateNextPreset();
            if ( nextID.empty() == false )
                CameraUserSettings::saveChosenPreset( nextID ); // 플레이어가 고른 시점은 다음 실행에도 남는다
            SW_LOG_INFO_ID( "CameraDirectorComponent.CameraPreset", "Camera preset -> '%#'", nextID.c_str() );
        }
        const CameraInputDef& inputDef = _director.getActivePreset()._input;
        if ( _inputCheckedPresetID.isEqual( _director.getActivePresetID(), TextCase::Exact ) == false )
            warnMissingPresetActions( pInput->getInputMap(), inputDef );
        CameraModeInput input;
        // 장치는 입력 맵이 정한다(게임의 `Camera.Look` · `Camera.LookHold` · `Camera.Zoom` — 맵에 없으면 그 조작은 0).
        if ( inputDef._lookSensitivity > 0.0f )
        {
            input._lookDelta = inputMap.getVector2D( _lookAction );
            input._bLookHeld = inputMap.isActionDown( _lookHoldAction ) ? SW_TRUE : SW_FALSE;
        }
        if ( inputDef._zoomStep > 0.0f && inputMap.wasActionTriggered( _zoomAction ) ) // 휠은 굴린 프레임, 패드 버튼 축은 누름 · 반복마다 한 칸
            input._zoomNotches = inputMap.getAxis1D( _zoomAction );
        if ( inputDef._panSpeed > 0.0f )
        {
            // 모드 입력의 팬은 (앞, 오른쪽) — 액션의 (x 오른쪽, y 앞)을 바꿔 넣는다.
            const float2 panInput = inputMap.getVector2D( _panAction );
            input._pan            = float2{ panInput._y, panInput._x };
        }
        if ( inputDef._rotateStep != Radians{} && inputMap.wasActionTriggered( _rotateAction ) )
        {
            const float32 rotateInput = inputMap.getAxis1D( _rotateAction );
            input._rotateSteps += rotateInput > 0.0f ? 1 : ( rotateInput < 0.0f ? -1 : 0 );
        }
        _director.applyInput( input, deltaTime );
    }

    void CameraDirectorComponent::warnMissingPresetActions( const InputMap& inputMap, const CameraInputDef& inputDef )
    {
        _inputCheckedPresetID                  = _director.getActivePresetID();
        const hashed_string* arrNeededAction[] = {
            inputDef._lookSensitivity > 0.0f ? &_lookAction : nullptr,
            inputDef._lookSensitivity > 0.0f && inputDef._bLookWhileHeld ? &_lookHoldAction : nullptr,
            inputDef._zoomStep > 0.0f ? &_zoomAction : nullptr,
            inputDef._panSpeed > 0.0f ? &_panAction : nullptr,
            inputDef._rotateStep != Radians{} ? &_rotateAction : nullptr,
        };
        for ( const hashed_string* pAction : arrNeededAction )
        {
            const bool bMissing = pAction != nullptr && pAction->empty() == false && inputMap.getActionHandle( *pAction ).isValid() == false;
            if ( bMissing )
            {
                SW_LOG_WARNING_ID( "Camera.PresetActionNotInInputMap", "Camera preset '%#' reads action '%#', which the InputMap does not have - that control does nothing", _inputCheckedPresetID.c_str(),
                                   pAction->c_str() );
            }
        }
    }

    void CameraDirectorComponent::collectPhotoModeInput( float32 unscaledDeltaTime )
    {
        const bool bPhotoInput = _bReadInput && _photoControls.isStarted();
        if ( bPhotoInput == false || GameInstanceSubsystem::findSubsystem<InputSubsystem>() == nullptr )
            return;
        const PhotoModeInput input = _photoControls.read( unscaledDeltaTime );
        // 조절 값은 PROPERTY 가 기준이다 — 에디터에서 바꾼 값이 다음 프레임부터 바로 듣도록 매 프레임 옮긴다.
        _photoMode.setSettings( _photoSettings );
        _photoMode.applyInput( input, unscaledDeltaTime );
    }

    void CameraDirectorComponent::resolveCamera()
    {
        const float32 deltaTime     = _pendingDeltaTime;
        _pendingDeltaTime           = 0.0f;
        _bResolvePending            = false;
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        CameraComponent*   pCamera  = getOwner().getComponent<CameraComponent>();

        // 암 충돌: 따로 준 질의가 없으면 씬의 물리(3D · 2D, 2D 콜라이더 포함)에 쓸어 본다(대상 자신의 바디는 모두 뺀다 — 피벗이 그 안에 있다).
        const GameObject* const  pTarget      = findTarget(); // 대상은 이 프레임에 한 번만 찾는다
        const CameraTarget       target       = computeTarget( pTarget );
        const CameraUserSettings userSettings = CameraUserSettings::makeFromGlobalVariables();
        _director.setUserSettings( userSettings );
        consumeTargetTeleport( pTarget );
        const ICameraCollisionProbe* pProbe = _pExternalProbe;
        if ( pProbe == nullptr && pManager != nullptr )
        {
            const uint64 targetID = pTarget != nullptr ? pTarget->getObjectID() : 0;
            if ( _pSceneProbe == nullptr )
                _pSceneProbe = make_unique<SceneCameraProbe>( *pManager, targetID );
            else
                _pSceneProbe->rebind( *pManager, targetID );
            pProbe = _pSceneProbe.get();
        }
        _director.setCollisionProbe( pProbe );
        (void)_director.step( deltaTime, target );
        _director.setCollisionProbe( nullptr );
        // 1인칭과 머리를 감추는 프리셋은 대상에게 알린다. 이 카메라가 화면일 때만이다(CCTV 가 보는 캐릭터의 머리는 남는다). 포토 모드는 포즈를 덮으므로 되돌린다.
        // shortcut: 디렉터를 끈(계산이 멈춘) 동안은 되돌리지 않는다, 디렉터를 켜고 끄는 콘텐츠가 생기면.
        const CameraViewDef& view      = _director.getActivePreset()._view;
        bool                 bHideHead = ( view._mode == CameraPresetMode::FirstPerson || view._bHideTargetHead ) && _photoMode.isActive() == false;
        if ( bHideHead && pManager != nullptr )
        {
            const CameraComponent* pFrame = pManager->getViews().findPrimaryCamera();
            // 화면 카메라가 이 카메라이거나, 화면 카메라의 매니저가 이 카메라를 따라갈 때다. 시퀀서 컷 카메라가 화면이면 매니저의 타깃이 그대로여도 머리가 남는다.
            const CameraManagerComponent* pScreenManager = pFrame != nullptr ? pFrame->getOwner().getComponent<CameraManagerComponent>() : nullptr;
            const bool                    bFollowed      = pScreenManager != nullptr && pScreenManager->getViewTarget() == owner.getHandle();
            bHideHead                                    = pFrame == nullptr || pFrame == pCamera || bFollowed;
        }
        setHeadHiddenTarget( bHideHead ? _target : GameObjectHandle{} );
        CameraPose pose = _director.getPose();
        // 행성 중력: 프리셋은 평지 좌표로 계산하고, 대상의 중력 좌표만큼 대상 발 둘레로 통째로 돌린다(언리얼 `SpringArm` 의 Inherit 회전 자리).
        // shortcut: 암 충돌 쓸기는 돌리기 전 자리에서 한다, 행성에서 카메라가 지형을 뚫는 콘텐츠가 생기면 프리셋 계산 안으로 옮긴다.
        const CharacterControllerComponent* const pTargetController = pTarget != nullptr ? pTarget->getComponent<CharacterControllerComponent>() : nullptr;
        if ( pTargetController != nullptr && pTargetController->getGravityFrame() != quaternion{} )
        {
            const quaternion& frame = pTargetController->getGravityFrame();
            const float3      feet  = pTargetController->getWorldPosition();
            pose._position          = feet + float3::transform( pose._position - feet, frame );
            pose._rotation          = quaternion::concatenate( pose._rotation, frame );
        }
        updateOcclusion( deltaTime, target, pProbe, pManager, pose );
        _channelImpulse.step( deltaTime );
        // 매니저가 보는 카메라의 흔들림은 매니저가 얹는다. 충격이 있을 때만 어느 매니저가 보는지 훑는다(프레임마다 매니저 전체를 도는 일을 피한다).
        const bool bManagerView = _channelImpulse.isActive() && pManager != nullptr && CameraManagerComponent::isViewTarget( *pManager, owner.getHandle() );
        if ( _channelImpulse.isActive() && bManagerView == false )
            pose = CameraPose::applyShake( pose, _channelImpulse.computeOffset( pose._position ) * userSettings._shakeScale );
        // 시퀀서 값 트랙(프로퍼티 트랙 `CameraDirectorComponent._fieldOfViewOverride` 등)이 키로 모는 값을 프리셋 포즈 위에 적용한다.
        // 시퀀서는 PostUpdate 틱에서 쓰고 이 계산은 틱 뒤라 같은 프레임에 보인다.
        if ( _fieldOfViewOverride > Radians{} )
            pose._fieldOfViewY = _fieldOfViewOverride.radians();
        if ( _focusDistanceOverride > 0.0f )
            pose._depthOfField._focusDistance = _focusDistanceOverride;
        pose._postProcess._exposureCompensation += _exposureOffset;
        // 포토 모드는 마지막에 덮는다 — 디렉터 상태는 그대로라서 끄면 이 줄만 빠진다.
        pose = _photoMode.makePose( pose );
        if ( pCamera == nullptr )
            return;
        CameraPose::applyToCamera( *pCamera, pose );
        const bool bDirectorCut = _director.consumeCut();
        if ( bDirectorCut || _bPhotoModeCut )
            pCamera->markCut();
        _bPhotoModeCut = false;
    }

    void CameraDirectorComponent::updateOcclusion( float32 deltaTime, const CameraTarget& target, const ICameraCollisionProbe* pProbe, GameObjectManager* pManager, CameraPose& inoutPose )
    {
        const CameraPresetDef&    preset = _director.getActivePreset();
        const CameraOcclusionDef& def    = preset._occlusion;
        // 시작점은 대상 초점을 피벗 높이로 올린 곳이다. 발끝에서 쏘면 바닥 턱 · 낮은 난간이 늘 가린 것으로 잡힌다.
        const float3 pivot = target._focus + float3{ 0.0f, preset._view._offset._y, 0.0f };
        if ( def._mode != CameraOcclusionMode::None || _occlusionFader.getOccluders().empty() == false )
        {
            _listOccluderID.clear();
            const bool bProbeUsable = def._mode != CameraOcclusionMode::None && pProbe != nullptr;
            if ( bProbeUsable && _photoMode.isActive() == false )
                pProbe->collectOccluders( pivot, inoutPose._position, def._radius, def._listLayer, _listOccluderID );
            _occlusionFader.step( def, _listOccluderID, deltaTime );
            if ( pManager != nullptr )
            {
                // 계층은 물체가 들어오거나 빠질 때만 다시 걷는다. 빠진 물체가 다른 물체의 자식을 막고 있었을 수 있어 통째로 다시 모은다.
                if ( _occluderObjectVersion != _occlusionFader.getSetVersion() )
                {
                    _listOccluderObject.clear();
                    for ( const CameraOcclusionFader::Occluder& occluder : _occlusionFader.getOccluders() )
                    {
                        const GameObject* pRoot = pManager->findGameObjectByID( occluder._objectID );
                        if ( pRoot != nullptr )
                            CameraDirectorComponentInternal::appendOccluderHierarchy( *pRoot, _listOccluderObject );
                    }
                    _occluderObjectVersion = _occlusionFader.getSetVersion();
                }
                for ( const Occluder& entry : _listOccluderObject )
                {
                    const CameraOcclusionFader::Occluder* pOccluder = _occlusionFader.findOccluder( entry._occluderID );
                    const GameObject*                     pObject   = pManager->findGameObjectByID( entry._objectID );
                    if ( pOccluder != nullptr && pObject != nullptr )
                        MeshComponent::setCameraFadeOnObject( *pObject, _occlusionFader.makeFade( *pOccluder ) );
                }
            }
        }
        // 구멍은 화면에서 대상 둘레 원이다(뷰마다 하나, 엔진 상수). 구멍 방식으로 흐린 물체가 남은 동안만 건다.
        // 포즈에 실어야 이 카메라를 뷰 타깃으로 따라가는 카메라 매니저의 카메라(화면을 그리는 쪽)까지 간다.
        float4     hole{ 0.0f, 0.0f, 0.0f, 0.0f };
        float2     screen{};
        const bool bHole = _occlusionFader.getMode() == CameraOcclusionMode::Hole && _occlusionFader.getOccluders().empty() == false;
        if ( bHole && CameraPose::tryComputeScreenPoint( inoutPose, target._aspectRatio, pivot, screen ) )
            hole = float4{ screen._x, screen._y, def._holeRadius, def._holeSoftness };
        inoutPose._occlusionHole = hole;
        const bool bNearFade     = _photoMode.isActive() == false;
        applyNearFade( bNearFade ? def.computeNearOpacity( float3::getDistance( inoutPose._position, pivot ) ) : 1.0f, pManager );
    }

    void CameraDirectorComponent::applyNearFade( float32 opacity, GameObjectManager* pManager )
    {
        _nearOpacity            = opacity;
        const bool bNothingToDo = opacity >= 1.0f && _listNearFadeObject.empty();
        if ( pManager == nullptr || bNothingToDo )
            return;
        const GameObject* const pTarget     = opacity < 1.0f ? findTarget() : nullptr;
        const bool              bSameTarget = pTarget != nullptr && ( _listNearFadeObject.empty() || _listNearFadeObject.front()._occluderID == pTarget->getObjectID() );
        if ( bSameTarget == false )
        {
            for ( const Occluder& entry : _listNearFadeObject )
            {
                const GameObject* pObject = pManager->findGameObjectByID( entry._objectID );
                if ( pObject != nullptr )
                    MeshComponent::setCameraFadeOnObject( *pObject, InstanceCameraFade{} );
            }
        }
        _listNearFadeObject.clear();
        if ( pTarget == nullptr )
            return;
        // 외형 부품은 자식 오브젝트라 계층을 함께 흐린다. 그림자 패스는 가림 값을 읽지 않아 그림자는 남는다.
        CameraDirectorComponentInternal::appendOccluderHierarchy( *pTarget, _listNearFadeObject );
        const InstanceCameraFade fade{ CameraOcclusionMode::Fade, opacity };
        for ( const Occluder& entry : _listNearFadeObject )
        {
            const GameObject* pObject = pManager->findGameObjectByID( entry._objectID );
            if ( pObject != nullptr )
                MeshComponent::setCameraFadeOnObject( *pObject, fade );
        }
    }

    void CameraDirectorComponent::releaseOcclusion()
    {
        applyNearFade( 1.0f, findMutableManager() );
        const GameObjectManager* pManager = findManager();
        for ( const Occluder& entry : _listOccluderObject )
        {
            const GameObject* pObject = pManager != nullptr ? pManager->findGameObjectByID( entry._objectID ) : nullptr;
            if ( pObject != nullptr )
                MeshComponent::setCameraFadeOnObject( *pObject, InstanceCameraFade{} );
        }
        _listOccluderObject.clear();
        _occlusionFader.clear();
        _occluderObjectVersion = _occlusionFader.getSetVersion();
    }

    void CameraDirectorComponent::onWorldOriginShifted( const float3& delta )
    {
        _focusPoint += delta;
        _director.applyWorldOffset( delta );
        _photoMode.applyWorldOffset( delta );
        _channelImpulse.applyWorldOffset( delta );
    }

    void CameraDirectorComponent::setHeadHiddenTarget( const GameObjectHandle& target )
    {
        if ( target == _headHiddenTarget )
            return;
        const GameObjectHandle previous   = _headHiddenTarget;
        _headHiddenTarget                 = target;
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        const GameObject* pPrevious = pManager->resolveGameObject( previous );
        if ( pPrevious != nullptr )
            MeshComponent::setFirstPersonViewOnObject( *pPrevious, false );
        const GameObject* pNext = pManager->resolveGameObject( target );
        if ( pNext != nullptr )
            MeshComponent::setFirstPersonViewOnObject( *pNext, true );
    }

    void CameraDirectorComponent::onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link )
    {
        if ( findTarget() != &traveler || _listGroupTarget.empty() == false )
            return;
        _director.onTargetTraversedLink( link );
        const SceneComponent* const pRoot = traveler.getPrimarySceneComponent();
        if ( pRoot != nullptr )
            (void)_targetTeleport.consume( *pRoot );
        _teleportTarget = _target;
    }

    void CameraDirectorComponent::consumeTargetTeleport( const GameObject* pTarget )
    {
        const SceneComponent* const pRoot = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
            return;
        const optional<TeleportType> teleport   = _targetTeleport.consume( *pRoot );
        const bool                   bNewTarget = _teleportTarget != _target;
        _teleportTarget                         = _target;
        // 새로 잡은 대상이 그 전에 순간이동한 것은 이 카메라의 일이 아니다. 그룹은 한 사람의 순간이동으로 화면을 끊지 않는다.
        const bool bSameSingleTarget = bNewTarget == false && _listGroupTarget.empty();
        if ( teleport.has_value() && bSameSingleTarget )
            _director.onTargetTeleported( *teleport );
    }

    CameraTarget CameraDirectorComponent::computeTarget( const GameObject* pTarget ) const
    {
        CameraTarget target;
        target._focus                     = _focusPoint; // 대상 오브젝트가 없을 때의 초점(직교 시점 게임)
        const GameObjectManager* pManager = findManager();
        const CameraComponent*   pCamera  = getOwner().getComponent<CameraComponent>();
        if ( pCamera != nullptr )
            target._aspectRatio = CameraPose::computeAspectRatio( *pCamera );
        if ( pManager == nullptr )
            return target;
        target._worldOrigin = pManager->getWorldOrigin();
        if ( _listGroupTarget.empty() == false )
        {
            // 그룹 카메라는 프레임마다 대상 자리를 모은다 — 한 화면의 대상은 몇 명이라 인라인 버퍼에 든다.
            static constexpr size_t                      kInlineGroupPointCount = 8;
            small_vector<float3, kInlineGroupPointCount> listPoint;
            for ( const GameObjectHandle& handle : _listGroupTarget )
            {
                const GameObject* pObject = pManager->resolveGameObject( handle );
                float3            position{};
                float32           yaw   = 0.0f;
                float32           pitch = 0.0f;
                if ( pObject != nullptr && CameraDirectorComponentInternal::tryGetFacing( *pObject, position, yaw, pitch ) )
                    listPoint.push_back( position );
            }
            if ( listPoint.empty() == false )
            {
                target              = CameraTarget::makeGroup( listPoint.data(), static_cast<uint32>( listPoint.size() ) );
                target._worldOrigin = pManager->getWorldOrigin();
                return target;
            }
        }
        if ( pTarget != nullptr )
            // 씬 컴포넌트가 없으면 target 의 기본 값을 그대로 쓴다
            (void)CameraDirectorComponentInternal::tryGetFacing( *pTarget, target._focus, target._yaw, target._pitch );
        return target;
    }

    const GameObject* CameraDirectorComponent::findTarget() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr ? pManager->resolveGameObject( _target ) : nullptr;
    }
} // namespace sw
