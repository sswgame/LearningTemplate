#include "pch.h"

#include "Engine/Character/PairedAnimation/PairedAnimationComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Character/CharacterDataCache.h"
#include "Engine/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief `_bStartOnPlay` 의 시작이 참가자의 클립 로딩을 기다리는 최대 틱 수입니다(네트워크 복원의 `kMaxPendingFrames` 와 같다). */
        constexpr uint16 kMaxStartRetryFrames{ 300 };

        struct PairedAnimationComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "PANM" };

            /** @brief 상태 바이트입니다. 머리 뒤에 세션 스냅샷 바이트(`PairedAnimationSessionSnapshot::writeBytes`)를 싣고, 비었으면 이을 세션이 없다. */
            static void serializeBody( StateIO& io, vector<uint8>& inoutSnapshotBytes )
            {
                io.header( kStateFormat );
                io.list( inoutSnapshotBytes );
            }
        };
    } // namespace

    SW_COMPONENT_STATE_CODEC( PairedAnimationComponent )

    PairedAnimationComponent::PairedAnimationComponent()
        : _def{}
        , _sessionID{ 0 }
        , _pendingStateBytes{}
        , _defReload{}
        , _startRetryFrames{ 0 }
        , _bSystemUser{ SW_FALSE }
        , _bStartOnPlay{ SW_FALSE }
        , _bStartPending{ SW_FALSE }
        , _reserved{ 0 }
    {
        // 세션은 씬의 프레임 시스템이 갱신한다. 틱은 `_bStartOnPlay` 의 첫 시작만 한다.
    }

    PairedAnimationComponent::~PairedAnimationComponent() = default;

    void PairedAnimationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        loadDef();
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return;
        PairedAnimationSystem::getOrCreate( *pManager ).registerUser();
        _bSystemUser = SW_TRUE;
        // 복원한 세션은 스스로 시작하지 않고 실린 진행에서 잇는다. 참가자의 클립을 읽는 중이면 첫 틱부터 다시 시도한다.
        if ( _pendingStateBytes.empty() == false )
        {
            (void)applyPendingState();
            _bStartPending = _pendingStateBytes.empty() ? SW_FALSE : SW_TRUE;
        }
        else
        {
            _bStartPending = _bStartOnPlay;
        }
    }

    void PairedAnimationComponent::serializeState( StateIO& io )
    {
        // 읽기는 `restoreState` 가 맡는다(참가자가 준비되기를 기다릴 수 있어 받은 자리에서 바로 읽지 않는다).
        SW_ASSERT( io.isWriting() );
        vector<uint8>                  snapshotBytes;
        PairedAnimationSessionSnapshot snapshot;
        const PairedAnimationSession*  pSession = findSession();
        if ( pSession != nullptr && pSession->captureResumeSnapshot( snapshot ) )
            (void)snapshot.writeBytes( snapshotBytes ); // 지면 비운 채다(이을 세션 없음)
        PairedAnimationComponentInternal::serializeBody( io, snapshotBytes );
    }

    void PairedAnimationComponent::restoreState( vector<uint8>&& bytes )
    {
        _pendingStateBytes = std::move( bytes );
        if ( hasBegunPlay() == false )
            return;
        GameObject*            pOwner   = getOwner();
        GameObjectManager*     pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        PairedAnimationSystem* pSystem  = pManager != nullptr ? PairedAnimationSystem::find( *pManager ) : nullptr;
        if ( pSystem != nullptr && _sessionID != 0 )
            pSystem->dropSession( _sessionID );
        _sessionID = 0;
        (void)applyPendingState();
        _bStartPending = _pendingStateBytes.empty() ? SW_FALSE : SW_TRUE;
    }

    PairedAnimationStartResult PairedAnimationComponent::applyPendingState()
    {
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        vector<uint8>      snapshotBytes;
        bool               bRead = false;
        {
            Archive archive( _pendingStateBytes.data(), static_cast<uint64>( _pendingStateBytes.size() ) );
            StateIO io( archive );
            PairedAnimationComponentInternal::serializeBody( io, snapshotBytes );
            io.end();
            bRead = io.isOk();
        }
        PairedAnimationSessionSnapshot snapshot;
        const bool                     bSnapshotRead = bRead && ( snapshotBytes.empty() || PairedAnimationSessionSnapshot::readBytes( snapshotBytes, snapshot ) == ReadResult::Read );
        const bool                     bRolesFit     = _def != nullptr && _listRoleObject.size() == _def->getRoles().size();
        if ( pManager == nullptr || bSnapshotRead == false || ( snapshotBytes.empty() == false && bRolesFit == false ) )
        {
            _pendingStateBytes.clear();
            SW_LOG_WARNING_ID( "PairedAnimation.SavedStateUnread", "'%#': the saved paired animation state of '%#' does not fit this asset - the session is not resumed",
                               pOwner != nullptr ? pOwner->getName().c_str() : "(no owner)", _pairedAnimationPath.c_str() );
            return PairedAnimationStartResult::InvalidSnapshot;
        }
        if ( snapshotBytes.empty() )
        {
            _pendingStateBytes.clear();
            return PairedAnimationStartResult::Started; // 이을 세션이 없었다
        }
        // 참가자는 역할 순서의 오브젝트 핸들이다. 상태 칸이라 복원이 안정 정체(저장 id)로 이 실행의 오브젝트에 다시 이었다.
        vector<PairedAnimationBinding> listBinding;
        for ( size_t roleIndex = 0; roleIndex < _listRoleObject.size(); ++roleIndex )
        {
            if ( _listRoleObject[roleIndex].isValid() == false )
                continue;
            GameObject*                pObject   = pManager->resolveGameObject( _listRoleObject[roleIndex] );
            SkeletalAnimatorComponent* pAnimator = pObject != nullptr ? pObject->getComponent<SkeletalAnimatorComponent>() : nullptr;
            if ( pAnimator == nullptr )
            {
                _pendingStateBytes.clear();
                SW_LOG_WARNING_ID( "PairedAnimation.SavedStateParticipantMissing", "'%#': paired animation '%#' role '%#' lost its participant - the session is not resumed", pOwner->getName().c_str(),
                                   _pairedAnimationPath.c_str(), _def->getRoles()[roleIndex]._name.c_str() );
                return PairedAnimationStartResult::ParticipantMissing;
            }
            listBinding.push_back( PairedAnimationBinding{ _def->getRoles()[roleIndex]._name, TComponentHandle<SkeletalAnimatorComponent>( pAnimator ) } );
        }
        const PairedAnimationStartResult result = PairedAnimationSystem::getOrCreate( *pManager ).restoreSession( *pManager, _def, listBinding, snapshot );
        if ( result == PairedAnimationStartResult::ParticipantNotReady && _startRetryFrames < kMaxStartRetryFrames )
            return result; // 바이트를 둔 채 다음 틱에 다시 시도한다
        _pendingStateBytes.clear();
        if ( result == PairedAnimationStartResult::Started )
        {
            _sessionID = snapshot._sessionID;
        }
        else
        {
            SW_LOG_WARNING_ID( "PairedAnimation.SavedStateRefused", "'%#': the saved paired animation session of '%#' was not resumed (result %#)", pOwner->getName().c_str(), _pairedAnimationPath.c_str(),
                               static_cast<uint32>( result ) );
        }
        return result;
    }

    void PairedAnimationComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bStartPending == SW_FALSE )
            return;
        _bStartPending = SW_FALSE;
        // 세션은 다른 오브젝트의 애니메이터를 바꾼다 — 틱 뒤에 시작한다.
        context.deferPostTickOnComponent( *this, []( PairedAnimationComponent& component, GameObjectManager& manager )
        {
            (void)manager;
            // 보관한 복원 바이트가 있으면 새로 시작하지 않고 그 진행을 잇는다(참가자의 클립을 기다린 경우).
            const bool                       bResume = component._pendingStateBytes.empty() == false;
            const PairedAnimationStartResult result  = bResume ? component.applyPendingState() : component.startSession( {} );
            if ( result == PairedAnimationStartResult::Started || ( bResume && component._pendingStateBytes.empty() ) )
            {
                component._startRetryFrames = 0;
                return; // 복원이 거절됐으면 `applyPendingState` 가 경고를 남겼다
            }
            // 참가자의 클립을 아직 읽는 중이면 정상 거절이다 — 다음 틱에 다시 시도한다. 상한을 넘게 준비되지 않으면 그때 오류다.
            const bool bWaitingForClips = result == PairedAnimationStartResult::ParticipantNotReady && component._startRetryFrames < kMaxStartRetryFrames;
            if ( bWaitingForClips )
            {
                ++component._startRetryFrames;
                component._bStartPending = SW_TRUE;
                return;
            }
            SW_LOG_ERROR_ID( "PairedAnimation.PairedAnimationDidNot", "'%#': paired animation '%#' did not start on play (result %#, waited %# ticks)", component.getOwner()->getName().c_str(),
                             component._pairedAnimationPath.c_str(), static_cast<uint32>( result ), static_cast<uint32>( component._startRetryFrames ) );
        } );
    }

    void PairedAnimationComponent::onEndPlay()
    {
        abortSession();
        GameObject*            pOwner   = getOwner();
        GameObjectManager*     pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        PairedAnimationSystem* pSystem  = ( pManager != nullptr && _bSystemUser == SW_TRUE ) ? PairedAnimationSystem::find( *pManager ) : nullptr;
        _bSystemUser                    = SW_FALSE;
        // 마지막 사용자가 떠나면 시스템을 뗀다(모듈을 내리면 컴포넌트가 먼저 지워진다 — `ISceneFrameSystem` 의 약속).
        if ( pSystem != nullptr && pSystem->unregisterUser() )
            pManager->removeFrameSystem( hashed_string( PairedAnimationSystem::kFrameSystemKey ) );
        Component::onEndPlay();
    }

    void PairedAnimationComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        static const hashed_string s_pathName( "_pairedAnimationPath" );
        if ( propertyName == s_pathName )
            loadDef();
    }

    void PairedAnimationComponent::setPairedAnimationPath( string_view path )
    {
        _pairedAnimationPath = string{ path };
        loadDef();
    }

    void PairedAnimationComponent::loadDef()
    {
        if ( _pairedAnimationPath.empty() )
            return;
        _defReload.markSeen();
        shared_ptr<const PairedAnimationDef> def = SharedAssetCache<PairedAnimationDef>::acquire( _pairedAnimationPath ).snapshot();
        if ( def == nullptr )
        {
            // 읽기 오류는 로더가 줄마다 남겼다. 지난 에셋으로 이어 가지 않는다.
            SW_LOG_ERROR_ID( "PairedAnimation.PairedAnimationCouldNot", "'%#': paired animation '%#' could not be loaded", getOwner() != nullptr ? getOwner()->getName().c_str() : "(no owner)", _pairedAnimationPath.c_str() );
            _def.reset();
            return;
        }
        _def = std::move( def );
    }

    PairedAnimationStartResult PairedAnimationComponent::startSession( const vector<PairedAnimationBinding>& listOtherBinding )
    {
        GameObject*                pOwner    = getOwner();
        GameObjectManager*         pManager  = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        SkeletalAnimatorComponent* pAnimator = pOwner != nullptr ? pOwner->getComponent<SkeletalAnimatorComponent>() : nullptr;
        // 파일을 고쳐 캐시가 다시 읽었으면 새 에셋으로 시작한다(돌고 있는 세션은 옛 에셋을 끝까지 쥔다).
        const bool bAssetReloaded = _pairedAnimationPath.empty() == false && _defReload.isStale();
        if ( bAssetReloaded )
            loadDef();
        if ( _def == nullptr || pManager == nullptr )
            return PairedAnimationStartResult::AssetNotLoaded;
        if ( pAnimator == nullptr )
        {
            SW_LOG_ERROR_ID( "PairedAnimation.PairedAnimationNeedsSkeletalAnimatorComponent", "'%#': paired animation needs a SkeletalAnimatorComponent on its object", pOwner->getName().c_str() );
            return PairedAnimationStartResult::ParticipantMissing;
        }
        if ( getSessionState() == PairedAnimationSessionState::Playing )
            return PairedAnimationStartResult::ParticipantBusy;
        vector<PairedAnimationBinding> listBinding;
        listBinding.reserve( listOtherBinding.size() + 1 );
        listBinding.push_back( PairedAnimationBinding{ hashed_string( _role ), TComponentHandle<SkeletalAnimatorComponent>( pAnimator ) } );
        listBinding.insert( listBinding.end(), listOtherBinding.begin(), listOtherBinding.end() );
        if ( appendRoleComponentBindings( *pManager, listBinding ) == false )
            return PairedAnimationStartResult::ParticipantMissing;
        uint32                           sessionID = 0;
        const PairedAnimationStartResult result    = PairedAnimationSystem::getOrCreate( *pManager ).startSession( *pManager, _def, listBinding, sessionID );
        if ( result == PairedAnimationStartResult::Started )
        {
            _sessionID = sessionID;
            recordRoleObjects( *pManager );
        }
        return result;
    }

    void PairedAnimationComponent::recordRoleObjects( GameObjectManager& manager )
    {
        const PairedAnimationSession* pSession = findSession();
        _listRoleObject.clear();
        if ( pSession == nullptr )
            return;
        const uint32 roleCount = static_cast<uint32>( pSession->getDef().getRoles().size() );
        _listRoleObject.reserve( roleCount );
        for ( uint32 roleIndex = 0; roleIndex < roleCount; ++roleIndex )
        {
            const TComponentHandle<SkeletalAnimatorComponent>& animator  = pSession->getRoleAnimator( roleIndex );
            const SkeletalAnimatorComponent*                   pAnimator = animator.isValid() ? manager.resolveComponent( animator ) : nullptr;
            const GameObject*                                  pObject   = pAnimator != nullptr ? pAnimator->getOwner() : nullptr;
            _listRoleObject.push_back( pObject != nullptr ? pObject->getHandle() : GameObjectHandle{} );
        }
    }

    bool PairedAnimationComponent::appendRoleComponentBindings( GameObjectManager& manager, vector<PairedAnimationBinding>& inoutListBinding ) const
    {
        // 역할을 적은 컴포넌트는 레지스트리에서 찾는다(등록 순서) — 씬의 오브젝트를 모두 모으지 않는다.
        const ComponentRegistry::View<PairedAnimationComponent> listPaired = manager.getComponentRegistry().getAll<PairedAnimationComponent>();
        for ( const PairedAnimationRoleDef& role : _def->getRoles() )
        {
            const bool bBound = VectorUtil::containsIf( inoutListBinding, [&role]( const PairedAnimationBinding& binding )
            { return binding._role == role._name; } );
            if ( bBound )
                continue;
            const SkeletalAnimatorComponent* pFound = nullptr;
            for ( const PairedAnimationComponent* pOther : listPaired )
            {
                GameObject*                      pObject    = pOther->getOwner();
                const bool                       bNamesRole = pObject != nullptr && pOther != this && pOther->_pairedAnimationPath == _pairedAnimationPath && hashed_string( pOther->_role ) == role._name;
                const SkeletalAnimatorComponent* pAnimator  = bNamesRole ? pObject->getComponent<SkeletalAnimatorComponent>() : nullptr;
                if ( pAnimator == nullptr )
                    continue;
                if ( pFound != nullptr )
                {
                    // 같은 역할을 적은 프롭이 둘이면 어느 쪽인지 고를 수 없다 — 조용히 첫째를 고르지 않는다.
                    SW_LOG_ERROR_ID( "PairedAnimation.PairedAnimationRoleNamed", "'%#': paired animation '%#' role '%#' is named by more than one object ('%#' and '%#')", getOwner()->getName().c_str(),
                                     _pairedAnimationPath.c_str(), role._name.c_str(), pFound->getOwner()->getName().c_str(), pObject->getName().c_str() );
                    return false;
                }
                pFound = pAnimator;
            }
            if ( pFound != nullptr )
                inoutListBinding.push_back( PairedAnimationBinding{ role._name, TComponentHandle<SkeletalAnimatorComponent>( pFound ) } );
        }
        return true;
    }

    void PairedAnimationComponent::abortSession()
    {
        GameObject*            pOwner   = getOwner();
        GameObjectManager*     pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        PairedAnimationSystem* pSystem  = pManager != nullptr ? PairedAnimationSystem::find( *pManager ) : nullptr;
        if ( pSystem != nullptr && _sessionID != 0 )
            pSystem->abortSession( *pManager, _sessionID );
    }

    PairedAnimationSessionState PairedAnimationComponent::getSessionState() const
    {
        const PairedAnimationSession* pSession = findSession();
        return pSession != nullptr ? pSession->getState() : PairedAnimationSessionState::Idle;
    }

    const PairedAnimationSession* PairedAnimationComponent::findSession() const
    {
        const GameObject*            pOwner   = getOwner();
        const GameObjectManager*     pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const PairedAnimationSystem* pSystem  = pManager != nullptr ? PairedAnimationSystem::find( *pManager ) : nullptr;
        return ( pSystem != nullptr && _sessionID != 0 ) ? pSystem->findSession( _sessionID ) : nullptr;
    }
} // namespace sw
