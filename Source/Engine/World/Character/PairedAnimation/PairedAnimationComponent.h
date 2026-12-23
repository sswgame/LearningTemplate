/**
 * @file PairedAnimationComponent.h
 * @brief 페어드 애니메이션을 시작하는 쪽의 컴포넌트입니다. 에셋 경로와 이 오브젝트의 역할을 데이터로 들고, 세션을 씬의 `PairedAnimationSystem` 에 맡깁니다.
 * @details 같은 오브젝트의 `SkeletalAnimatorComponent` 가 `_role` 역할로 묶이고, 나머지 역할은 부르는 쪽(상호작용, 게임플레이)이 바인딩으로 넘긴다.
 *          넘기지 않은 역할은 같은 에셋을 가리키고 그 역할을 적은 다른 `PairedAnimationComponent`(활 · 화살 같은 프롭 — 역할을 자기 데이터로 든다)의 애니메이터로 묶는다.
 *          그런 컴포넌트가 둘 이상이면 고를 수 없어 오류다. `_bStartOnPlay` 를 켜면 플레이가 시작된 뒤 첫 틱 뒤에 스스로 세션을 시작한다(쇼케이스 · 시나리오).
 *          `startSession` · `abortSession` 은 게임 스레드, 틱 밖에서 부른다(세션이 다른 오브젝트의 애니메이터를 바꾼다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSession.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class PairedAnimationDef;
    class StateIO;

    /**
     * @class PairedAnimationComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "Animation", DisplayName = "Paired Animation", Tooltip = "Starts a paired animation (*.pairedanim.xml) that plays several objects on one timeline" )
    class SW_API PairedAnimationComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PairedAnimationComponent );

        explicit PairedAnimationComponent( GameObject& owner );
        ~PairedAnimationComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief `_bStartOnPlay` 가 켜졌으면 첫 틱에 세션 시작을 틱 뒤로 미룹니다(다른 참가자의 애니메이터가 모두 선 뒤). 그 밖에는 할 일이 없습니다. */
        void onTick( TickContext& context ) override;
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 에셋 경로를 바꾸고 다시 읽습니다. */
        void          setPairedAnimationPath( string_view path );
        const string& getPairedAnimationPath() const { return _pairedAnimationPath.path(); }
        /** @brief 에셋을 직접 정합니다(테스트와 절차 생성용이며 저장되지 않습니다). */
        void setPairedAnimationDef( shared_ptr<const PairedAnimationDef> def ) { _def = std::move( def ); }
        /** @brief 이 오브젝트의 애니메이터가 맡을 역할을 정합니다. */
        void          setRole( string_view roleName ) { _role = string{ roleName }; }
        const string& getRole() const { return _role; }

        /**
         * @brief 세션을 시작합니다(게임 스레드, 틱 밖). 이 오브젝트의 애니메이터는 `_role` 로 묶고, @p listOtherBinding 은 다른 역할입니다.
         * @details 이미 재생 중인 이 컴포넌트의 세션이 있으면 거절합니다(`ParticipantBusy`). @p listOtherBinding 에 없는 역할은 그 역할을 적은 다른 컴포넌트로
         *          묶습니다(파일 머리말).
         */
        [[nodiscard]] PairedAnimationStartResult startSession( const vector<PairedAnimationBinding>& listOtherBinding );
        /** @brief 이 컴포넌트가 시작한 세션을 중단합니다. */
        void abortSession();
        /** @brief 마지막으로 시작한 세션의 상태입니다. 시작하지 않았거나, 끝나 목록에서 빠졌으면 `Idle` 입니다. */
        FUNCTION( Watch = "PairedAnimation.SessionState", Tooltip = "PairedAnimationSessionState name of the last session the target's PairedAnimationComponent started" )
        PairedAnimationSessionState getSessionState() const;

        /**
         * @brief 이 컴포넌트가 시작한 세션의 진행(`PairedAnimationSession::captureResumeSnapshot`)을 쓰고 읽습니다(`SW_COMPONENT_STATE_CODEC`). 키 · 세이브가 세션 도중에 걸려도
         *        복원이 참가자들을 같은 타임라인 시각에서 잇는다. 참가자는 역할 순서의 오브젝트 핸들(`_listRoleObject`)이고, 상태 칸이라 복원이 안정 정체로 다시 잇는다.
         */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 시작 전에 받은 상태는 `_restore` 가 들고 있다가 `onBeginPlay` 가 스스로 시작하기 대신 연다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /**
         * @brief 읽은 진행으로 세션을 다시 세웁니다.
         * @details 재생 중이던 이 컴포넌트의 세션은 중단하지 않고 목록에서 뺀다(`PairedAnimationSystem::dropSession`). 참가자 애니메이터는 복원이 이미 되돌렸으니 종료 크로스페이드로 덮지 않는다.
         */
        void onStateApplied( bool bRestored ) override;

    private:
        /** @brief 읽은 진행(`_resumeSnapshotBytes`)으로 세션을 다시 세웁니다. 참가자의 클립을 아직 읽는 중이면(`ParticipantNotReady`) 바이트를 둔 채 그 결과를 돌려준다(틱이 다시 시도한다). */
        PairedAnimationStartResult resumeHeldSession();
        /** @brief 첫 시작을 기다리는지 정하고, 기다리는 동안만 틱을 켭니다(시작 뒤 세션은 프레임 시스템이 갱신해 이 컴포넌트의 틱은 쉰다). */
        void setStartPending( bool bPending );
        /** @brief 마지막으로 시작한 세션입니다. 없거나 목록에서 빠졌으면 nullptr 입니다. */
        const PairedAnimationSession* findSession() const;
        /** @brief 경로의 에셋을 캐시(`SharedAssetCache<PairedAnimationDef>`)에서 받습니다. 경로가 비면 코드가 넣은 에셋을 그대로 둡니다. */
        void loadDef();
        /**
         * @brief @p inoutListBinding 에 없는 에셋 역할을, 같은 에셋 경로와 그 역할을 적은 다른 컴포넌트의 애니메이터로 채웁니다.
         * @return 한 역할을 적은 컴포넌트가 둘 이상이면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool appendRoleComponentBindings( GameObjectManager& manager, vector<PairedAnimationBinding>& inoutListBinding ) const;

    private:
        PROPERTY( Category = "Animation", DisplayName = "Paired Animation", Tooltip = "Roles, clips, alignment and shared notifies (*.pairedanim.xml)" )
        AssetRef<PairedAnimationDef> _pairedAnimationPath;
        PROPERTY( Category = "Animation", DisplayName = "Role", Tooltip = "Role this object's skeletal animator plays in the paired animation" )
        string _role{};

        PROPERTY( RuntimeState, HideInInspector )
        vector<GameObjectHandle> _listRoleObject{}; ///< 시작한 세션의 역할(에셋 순서)마다 참가 오브젝트, 바인딩 없는 역할은 빈 핸들. 상태 코덱의 진행과 짝이다

        shared_ptr<const PairedAnimationDef> _def;
        PROPERTY( Transient )
        uint32 _sessionID; ///< 마지막으로 시작한 세션 id(없으면 0)
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        PROPERTY( Transient )
        vector<uint8> _resumeSnapshotBytes; ///< 읽었지만 참가자가 준비되기를 기다리는 세션 진행. 그 동안 쓰기는 이것을 그대로 쓴다
        PROPERTY( Transient )
        AssetReloadWatch<PairedAnimationDef> _defReload; ///< 에셋을 받을 때의 `SharedAssetCache<PairedAnimationDef>::getReloadCount`. 달라지면 시작 전에 다시 받는다
        PROPERTY( Transient )
        uint16 _startRetryFrames; ///< 플레이 시작 때 참가자의 클립이 아직 로딩 중이라(`ParticipantNotReady`) 시작을 미룬 틱 수. 상한을 넘으면 오류다
        PROPERTY( Transient )
        uint8 _bSystemUser; ///< 씬의 `PairedAnimationSystem` 사용자로 올렸다(끝에서 내린다)
        PROPERTY( Category = "Animation", DisplayName = "Start On Play", Tooltip = "Start the session by itself right after play begins; other roles bind to components naming the same asset and that role" )
        uint8 _bStartOnPlay : 1;
        PROPERTY( Transient )
        uint8                  _bStartPending : 1; ///< 플레이가 시작돼 첫 틱에 시작을 미뤄야 한다
        [[maybe_unused]] uint8 _reserved      : 6;
    };
} // namespace sw
