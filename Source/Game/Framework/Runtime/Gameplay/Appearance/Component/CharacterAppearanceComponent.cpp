#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/Rendering/Visual/2D/SpriteRenderUtil.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/BodySurfacePick.h"
#include "Engine/World/Character/Fit/CharacterLODSettings.h"
#include "Engine/World/Character/Fit/CharacterMeshUtil.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Character/Fit/FitPartDef.h"
#include "Engine/World/Character/Fit/FitSolver.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/ResolvedSocketTable.h"
#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Character/Socket/SocketPartPoolSubsystem.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Destruction/FractureBaseComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceMeshPart.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterBodyDynamicsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

namespace sw
{
    /**
     * @struct CharacterAppearanceInFlightTable
     * @brief 짓는 중인 조립(짓기 키 → 짓기)입니다. 같은 프레임에 스폰한 같은 차림이 캐시를 다 놓치고(캐시는 짓기가 끝나야 찬다) 따로 짓지 않게 나눈다 —
     *        Mutable · DDC 가 진행 중인 같은 요청을 합치는 자리. 약한 참조라 걸기를 마친 짓기는 사라진다. 게임 스레드에서만 쓴다.
     * @details GameFramework 의 모듈 부분이라 엔진 범위와 함께 생기고 사라진다(구운 메시 표 `AppearanceBakedMeshSubsystem` 과 같은 자리). 게임 서비스가 없는 실행(테스트)은 나누지 않는다.
     */
    struct CharacterAppearanceInFlightTable
    {
        static constexpr const utf8* kModuleProviderName = "CharacterAppearanceInFlightTable";

        unordered_map<uint64, weak_ptr<CharacterAppearanceMeshBuild>> _mapBuild;
    };

    SW_MODULE_PROVIDER( Engine, CharacterAppearanceInFlightTable, CharacterAppearanceInFlightTable );

    /**
     * @class AppearanceReloadSystem
     * @brief 에셋 핫 리로드 대조를 다시 읽기 판이 오른 프레임에만 합니다. 할 일 없는 외형 컴포넌트는 틱하지 않습니다.
     * @details 첫 외형 컴포넌트의 `onRegister` 가 붙이고 마지막의 `onUnregister` 가 뗀다. 대조는 메시를 쥐고 캐시를 찾으므로 틱 뒤 큐(게임 스레드)에서 한다.
     */
    class AppearanceReloadSystem final : public ISceneMainFrameSystem
    {
    public:
        static constexpr const utf8* kFrameSystemKey = "AppearanceReloadSystem";

        AppearanceReloadSystem()
            : _listHandleScratch{}
            , _checkedEpoch{ 0 }
        {
        }

        void runMain( GameObjectManager& manager, GameSeconds /*deltaTime*/ ) override
        {
            if ( SharedAssetCacheLookup::getReloadEpoch() == _checkedEpoch )
                return;
            manager.deferFrameSystemPass<AppearanceReloadSystem>( []( AppearanceReloadSystem& system, GameObjectManager& owner )
            { system.runFramePass( owner ); } );
        }
        /** @brief 틱 뒤 큐에 일을 넣기만 한다. */
        SceneFrameAccess getFrameAccess() const override { return SceneFrameAccess{}; }

    private:
        void runFramePass( GameObjectManager& manager )
        {
            const uint32 epoch       = SharedAssetCacheLookup::getReloadEpoch();
            bool         bAllChecked = true;
            manager.forEachActiveRegistered<CharacterAppearanceComponent>( _listHandleScratch, [&bAllChecked, epoch]( CharacterAppearanceComponent& appearance )
            { bAllChecked = appearance.updateReloadedAssets( epoch ) && bAllChecked; } );
            // 꺼진 것은 다시 켜질 때까지 대조하지 않는다 — 남아 있는 동안 판을 닫지 않고 다음 프레임에 다시 본다.
            manager.forEachInactiveRegistered<CharacterAppearanceComponent>( _listHandleScratch, [&bAllChecked, epoch]( CharacterAppearanceComponent& appearance )
            { bAllChecked = appearance.isReloadChecked( epoch ) && bAllChecked; } );
            if ( bAllChecked )
                _checkedEpoch = epoch;
        }

    private:
        vector<ComponentHandle> _listHandleScratch;
        uint32                  _checkedEpoch; ///< 모든 컴포넌트가 대조를 마친 다시 읽기 판
    };

    /**
     * @class AppearanceJobSystem
     * @brief 한 프레임에 몰리는 외형의 게임 스레드 일(조립 · 메시 짓기 내기와 걸기)을 프레임당 시간 상한(`CharacterMeshCacheSettings::_frameBudgetMicroseconds`)으로 나눕니다.
     * @details 먼저 온 것부터 하고, 기다리는 캐릭터는 지난 차림을 그린다. 처음 입는 것은 지난 차림이 없어 입을 때까지 나타나지 않는다(`isOutfitReady` — 언리얼 Mutable 이 생성 전의 몸을 숨기는 자리). 상한이 있는 동안은 시작한 메시 조립을 걸고 나서 새로 조립한다(`isAssembleHeldByMesh`). 하나가 상한보다 길어도 프레임마다 하나는 한다. 조립 하나는 여러 걸음이고(`assemble`), 걸음이 남은 것은 줄 맨 앞을 지킨다. 결정적 실행이나 설정이 없는 범위는 상한이 없어 요청한 프레임에 모두 한다.
     *          리플레이를 기록하거나 트는 동안도 상한이 없다 — 조립은 부품의 물리 바디를 만들고 지우므로 벽시계가 정한 틱에 하면 기록과 재생이 갈린다. 키를 찍을 때는 남은 줄을 먼저 비운다(`finishPendingJobs`).
     *          첫 외형 컴포넌트의 `onRegister` 가 붙이고 마지막의 `onUnregister` 가 뗀다.
     */
    class AppearanceJobSystem final : public ISceneMainFrameSystem
    {
    public:
        static constexpr const utf8* kFrameSystemKey = "AppearanceJobSystem";

        AppearanceJobSystem()
            : _listJob{}
            , _budget{}
        {
        }

        void runMain( GameObjectManager& manager, GameSeconds /*deltaTime*/ ) override
        {
            const CharacterMeshCacheSettings* const pSettings = GameInstanceSubsystem::findSubsystem<const CharacterMeshCacheSettings>();
            _budget                                           = ControlSystem::makeFrameBudget( manager, pSettings != nullptr ? pSettings->_frameBudgetMicroseconds : 0u );
            if ( _listJob.empty() )
                return;
            manager.deferFrameSystemPass<AppearanceJobSystem>( []( AppearanceJobSystem& system, GameObjectManager& owner )
            { system.runFramePass( owner ); } );
        }
        /** @brief 틱 뒤 큐에 일을 넣기만 한다. */
        SceneFrameAccess getFrameAccess() const override { return SceneFrameAccess{}; }
        /** @brief 상한 없이 줄을 비웁니다. 다음 `runMain` 까지 상한이 없어, 상태를 찍은 뒤 첫 틱 앞의 요청도 그 자리에서 한다. */
        void finishPendingJobs( GameObjectManager& manager ) override
        {
            _budget = FrameTimeBudget{};
            runFramePass( manager );
        }

        /** @brief @p appearance 를 줄 끝에 세웁니다. 이미 서 있으면 그대로 둔다 — 차례가 오면 `runQueuedJob` 가 그때 남은 일을 한다. */
        void enqueue( CharacterAppearanceComponent& appearance )
        {
            if ( appearance._bJobQueued == SW_TRUE )
                return;
            appearance._bJobQueued = SW_TRUE;
            _listJob.push_back( TComponentHandle<CharacterAppearanceComponent>{ &appearance } );
        }

        /** @brief 예약된 조립을 지금 합니다. @p bCanWait 이면 앞에 선 것이 없고, 이번 프레임의 시간이 남았고, 짓는 메시를 기다리지 않을 때만 하고, 아니면 줄을 세웁니다. */
        void assembleOrEnqueue( CharacterAppearanceComponent& appearance, bool bCanWait )
        {
            const bool bHasTime = _budget.isUnlimited() || ( _listJob.empty() && _budget.isExhausted() == false && appearance.isAssembleHeldByMesh() == false );
            if ( bCanWait && bHasTime == false )
            {
                enqueue( appearance );
                return;
            }
            const bool bLimited = bCanWait && _budget.isUnlimited() == false;
            do
            {
                _budget.start();
                appearance.runScheduledAssemble( bLimited );
                _budget.stop();
            } while ( appearance.hasAssembleStepLeft() && _budget.isExhausted() == false );
            if ( appearance.hasAssembleStepLeft() )
                enqueue( appearance );
        }

    private:
        void runFramePass( GameObjectManager& manager )
        {
            SW_PROFILE_SCOPE( "GT.Appearance.frameJobs" );
            // 도는 동안 선 것(조립이 다시 부른 조립 · 메시를 기다려 다시 선 조립)은 다음 프레임의 몫이다.
            const size_t jobCount  = _listJob.size();
            size_t       doneCount = 0;
            bool         bRanJob   = false;
            while ( doneCount < jobCount )
            {
                if ( bRanJob && _budget.isExhausted() )
                    break;
                CharacterAppearanceComponent* pAppearance = manager.resolveComponent( _listJob[doneCount] );
                if ( pAppearance == nullptr || pAppearance->isPendingDestroy() )
                {
                    ++doneCount;
                    continue;
                }
                pAppearance->_bJobQueued = SW_FALSE;
                _budget.start();
                bRanJob = pAppearance->runQueuedJob( manager, _budget.isUnlimited() == false ) || bRanJob;
                _budget.stop();
                if ( pAppearance->hasAssembleStepLeft() )
                {
                    // 걸음이 남았다. 자리를 지켜, 시간이 남았으면 바로 잇고 아니면 다음 프레임에 먼저 잇는다.
                    pAppearance->_bJobQueued = SW_TRUE;
                    continue;
                }
                ++doneCount;
                if ( pAppearance->_bAssembleScheduled == SW_TRUE )
                    enqueue( *pAppearance );
            }
            _listJob.erase( _listJob.begin(), _listJob.begin() + static_cast<ptrdiff_t>( doneCount ) );
        }

    private:
        vector<TComponentHandle<CharacterAppearanceComponent>> _listJob; ///< 할 일이 있는 외형 컴포넌트(먼저 온 것부터)
        FrameTimeBudget                                        _budget;  ///< 이번 프레임의 시간. 첫 `runMain` 전에는 상한이 없다
    };

    namespace
    {
        struct CharacterAppearanceComponentInternal
        {
            /**
             * @brief 유닛 공간(뼈가 사는 공간)의 컴포넌트입니다 — 스켈레탈 메시가 있으면 그것이고, 없으면 주 컴포넌트입니다.
             * @details 몸 메시는 캡슐(주 컴포넌트) 아래에 오프셋을 두고 붙기도 한다(모래에 빠짐 · 앉은 자리 보정). 소켓을 주 컴포넌트 공간으로 읽으면 그 오프셋을 잃어
             *          모자 같은 소켓 부품이 몸을 따라가지 않았다. 언리얼에서 부착물이 메시 컴포넌트에 붙는 것과 같은 자리다.
             */
            static const SceneComponent* findUnitScene( const GameObject& object )
            {
                const SkeletalMeshComponent* pMesh = object.getComponent<SkeletalMeshComponent>();
                return pMesh != nullptr ? static_cast<const SceneComponent*>( pMesh ) : object.getPrimarySceneComponent();
            }

            /**
             * @brief @p holder 의 유닛 공간에서 주 컴포넌트 공간으로 가는 행렬입니다(소켓 바인딩은 주 컴포넌트를 따른다). 유닛이 주 컴포넌트이거나 없으면 단위 행렬입니다.
             * @details 부품마다가 아니라 홀더마다 한 번 만든다 — 역행렬이 들어 있어 포즈마다 도는 `refreshSocketTransforms` 가 부품 수만큼 되풀이하지 않게 한다.
             */
            static float4x4 makeUnitToHolder( const GameObject& holder )
            {
                const SceneComponent* pPrimary      = holder.getPrimarySceneComponent();
                const SceneComponent* pUnit         = findUnitScene( holder );
                const bool            bSeparateUnit = pPrimary != nullptr && pUnit != nullptr && pUnit != pPrimary;
                if ( bSeparateUnit == false )
                    return float4x4::Identity;
                return pUnit->getWorldMatrix() * pPrimary->getWorldMatrix().inverse();
            }

            /** @brief 부품을 붙일 때 바인딩에 적는 소켓 이름(첫 후보)입니다. */
            static hashed_string getBindSocketName( const ResolvedPart& part )
            {
                return part._placement._listSocket.empty() ? hashed_string{} : part._placement._listSocket[0];
            }

            /** @brief 바인딩이 @p holder 의 소켓 @p socketName 에 붙어 있으면 true 입니다. */
            static bool isBoundTo( const SocketAttachmentComponent& binding, const GameObjectHandle& holder, const hashed_string& socketName )
            {
                return binding.getState() == SocketBindingState::Attached && binding.getHolder() == holder && binding.getSocketName() == socketName;
            }

            /** @brief 쉬는 소켓 부품 풀의 열쇠입니다. 머티리얼 · 렌더 깃발을 입힌 부품은 그 값마다 따로 쉰다 - 프리팹 그대로인 부품을 꺼낸 쪽이 남의 값을 받지 않게 한다. */
            static hashed_string makePoolKey( const hashed_string& asset, const hashed_string& material, const optional<PrimitiveRenderFlags>& renderFlags )
            {
                if ( material.empty() && renderFlags.has_value() == false )
                    return asset;
                StringBuilder<constant::buffer::kMax512> key;
                key.append( asset.view() ).append( '#' ).append( material.view() );
                if ( renderFlags.has_value() )
                {
                    key.appendFormat( "#%#,%#,%#,%#,%#", renderFlags->_bCastShadow, renderFlags->_bRenderInMainPass, renderFlags->_bRenderInCapture, renderFlags->_renderLayerMask,
                                      renderFlags->_lightingChannels );
                }
                return hashed_string( key.view() );
            }

            /** @brief 물리로 놓은 부품 @p object 를 그 자리에서 조각냅니다(`AppearanceBreakMode::Debris`). 파괴 컴포넌트가 없으면 오류를 남기고 통째로 둡니다. */
            static void breakReleasedPart( GameObject& object, const hashed_string& partName, float32 strain, float32 impulse, const CatalogKey<CharacterAppearanceDef>& presetID )
            {
                FractureBaseComponent* const pFracture = object.getComponent<FractureBaseComponent>();
                const SceneComponent* const  pScene    = object.getPrimarySceneComponent();
                if ( pFracture == nullptr || pScene == nullptr )
                {
                    SW_LOG_ERROR_ID( "CharacterAppearance.DebrisWithoutFracture", "외형 '%#' 의 부품 '%#' 은 breakMode=Debris 인데 프리팹에 파괴 컴포넌트가 없다 - 통째로 떨어진다", presetID.c_str(), partName.c_str() );
                    return;
                }
                GimmickUtil::breakAtCenter( *pFracture, pScene->getWorldPosition(), strain, impulse );
            }

            /** @brief 부품 @p partName 의 구간 컴포넌트 하나를 @p owner 에서 지웁니다. 이미 사라진 핸들은 건너뛰고, 못 지우면 경고한다. */
            static void removeSection( GameObjectManager& manager, GameObject& owner, const TComponentHandle<MeshSectionComponent>& handle, const hashed_string& partName,
                                       const CatalogKey<CharacterAppearanceDef>& presetID )
            {
                MeshSectionComponent* pSection = manager.resolveComponent( handle );
                if ( pSection != nullptr && owner.removeComponent( pSection ) == false )
                    SW_LOG_WARNING_ID( "CharacterAppearance.AppearanceCouldNotRemove", "Appearance '%#' could not remove a section component of part '%#'", presetID.c_str(), partName.c_str() );
            }

            /** @brief @p owner 에 구간 컴포넌트를 붙입니다. 조립이 다시 붙이므로 세이브에 싣지 않는다(`Component::setTransient`). 못 붙이면 오류를 남기고 nullptr 입니다. */
            static MeshSectionComponent* addSection( GameObject& owner, const hashed_string& partName, const CatalogKey<CharacterAppearanceDef>& presetID )
            {
                MeshSectionComponent* pSection = owner.addComponent<MeshSectionComponent>();
                if ( pSection == nullptr )
                {
                    SW_LOG_ERROR_ID( "CharacterAppearance.AppearancePartCouldNot2", "Appearance '%#' part '%#' could not get a section component", presetID.c_str(), partName.c_str() );
                    return nullptr;
                }
                pSection->setTransient( true ); // 세이브에 실리면 불러온 뒤 다시 붙인 것과 겹치고, 합친 메시가 없는 몸에서 되살아나 없는 구간을 찾는다
                return pSection;
            }

            /**
             * @brief 부품의 `<Section>` 을 그립니다 — 주 메시 @p main 이 첫 구간을, 오브젝트 @p owner 의 구간 컴포넌트가 나머지를 자기 머티리얼로 그린다.
             * @details @p inoutListSection 은 이 부품이 전에 만든 구간 컴포넌트다 — 다 지우고 새로 만든다(구간 수 · 이름이 외형마다 다르다). 구간을 적지 않은 부품은 지우기만 한다.
             *          주 메시의 메시 id 도 여기서 바꾼다. 옛 구간 컴포넌트를 지운 뒤 메시와 첫 구간 이름을 함께 걸어(`setMeshIDAndSection`) 새 메시를 옛 구간 이름으로 대조하지 않는다.
             */
            static void applyPartSections( GameObjectManager& manager, GameObject& owner, MeshComponent& main, const ResolvedPart& part,
                                           vector<TComponentHandle<MeshSectionComponent>>& inoutListSection, const CatalogKey<CharacterAppearanceDef>& presetID )
            {
                const bool bSameMesh = string_view( main.getMeshID() ) == part._asset.view();
                // 이미 같은 메시 · 구간 · 머티리얼이면 그대로 둔다 — 조립은 자주(로드를 기다리는 동안 프레임마다) 다시 불리고, 새로 만들면 머티리얼을 매번 다시 잡는다.
                bool bSame = bSameMesh && part._listSection.empty() == false && inoutListSection.size() + 1 == part._listSection.size() &&
                             main.getSectionName() == part._listSection.front()._name && main.getMaterialPath() == part._listSection.front()._material.getKey();
                for ( size_t index = 0; bSame && index < inoutListSection.size(); ++index )
                {
                    const MeshSectionComponent* pSection = manager.resolveComponent( inoutListSection[index] );
                    bSame                                = pSection != nullptr && pSection->getSectionName() == part._listSection[index + 1]._name && pSection->getMaterialPath() == part._listSection[index + 1]._material.getKey();
                }
                if ( bSame )
                    return;
                for ( const TComponentHandle<MeshSectionComponent>& handle : inoutListSection )
                {
                    removeSection( manager, owner, handle, part._partName, presetID );
                }
                inoutListSection.clear();
                // 메시가 바뀌면 첫 구간 이름(없으면 빈 이름 = 메시 전체)을 함께 건다. 그대로면 이름을 건드리지 않는다 — 합친 몸은 합친 메시의 구간 이름을 따로 건다(`applyMergedMeshes`).
                if ( bSameMesh == false )
                    main.setMeshIDAndSection( part._asset.view(), part._listSection.empty() ? hashed_string{} : part._listSection.front()._name );
                if ( part._listSection.empty() )
                    return;
                main.setSectionName( part._listSection.front()._name );
                main.setMaterialPath( part._listSection.front()._material.path() );
                for ( size_t index = 1; index < part._listSection.size(); ++index )
                {
                    MeshSectionComponent* pSection = addSection( owner, part._partName, presetID );
                    if ( pSection == nullptr )
                        continue;
                    pSection->setSectionName( part._listSection[index]._name );
                    pSection->setMaterialPath( part._listSection[index]._material.path() );
                    pSection->followSourceMesh();
                    inoutListSection.push_back( TComponentHandle<MeshSectionComponent>{ pSection } );
                }
            }

            /** @brief 합친 부품의 조각마다 몸 오브젝트 @p owner 의 구간 컴포넌트를 맞춥니다 — 모자라면 더하고 남으면 지우고, 이름 · 머티리얼을 조각의 것으로 한다. */
            static void applyMergedSections( GameObjectManager& manager, GameObject& owner, const MeshMergePart& merge, const ResolvedPart& part,
                                             vector<TComponentHandle<MeshSectionComponent>>& inoutListSection, const CatalogKey<CharacterAppearanceDef>& presetID )
            {
                // 구간을 적지 않은 조각은 조각 전체가 하나다 — 목록을 복사하지 않고 한 칸짜리 대체를 가리킨다.
                const MeshMergePart::SectionSelection        fallbackPiece{ hashed_string{}, merge._name, merge._material };
                const MeshMergePart::SectionSelection* const pListPiece = merge._listSection.empty() ? &fallbackPiece : merge._listSection.data();
                const size_t                                 pieceCount = merge._listSection.empty() ? 1u : merge._listSection.size();
                while ( inoutListSection.size() > pieceCount )
                {
                    removeSection( manager, owner, inoutListSection.back(), part._partName, presetID );
                    inoutListSection.pop_back();
                }
                inoutListSection.resize( pieceCount );
                for ( size_t index = 0; index < pieceCount; ++index )
                {
                    MeshSectionComponent* pSection = manager.resolveComponent( inoutListSection[index] );
                    if ( pSection == nullptr )
                    {
                        pSection = addSection( owner, part._partName, presetID );
                        if ( pSection == nullptr )
                            continue;
                        inoutListSection[index] = TComponentHandle<MeshSectionComponent>{ pSection };
                    }
                    pSection->setSectionName( pListPiece[index]._name );
                    if ( pListPiece[index]._material.empty() == false )
                        pSection->setMaterialPath( pListPiece[index]._material.view() );
                    pSection->followSourceMesh();
                }
            }

            /** @brief 병합한 메시를 같은 차림끼리 나누는 캐시 키에 섞는 값입니다(구운 메시와 키가 겹치지 않게). */
            static constexpr uint64 kMergedMeshKeySalt = 0x4D45524745ull; // "MERGE"

            /** @brief 오브젝트의 메시 컴포넌트마다 @p func 를 부릅니다. */
            template <typename Func>
            static void forEachMesh( const GameObject& object, Func&& func )
            {
                object.forEachComponentOfType<MeshComponent>( [&func]( MeshComponent* pMesh )
                { func( *pMesh ); } );
            }

            /**
             * @brief 슬롯 덮어쓰기(`setSlotItem`)를 슬롯 요청에 겁니다. 없는 슬롯은 더하고, 바꾼 슬롯의 보이는 외형 · 상태는 아이템 기본으로 되돌린다(꾸미기 · 피해는 남긴다).
             * @details 조립(`assemble`)과 선택 담기(`captureSelection`)가 같은 결과를 내도록 한 곳에 둔다.
             */
            static void applySlotOverrides( const vector<AppearanceSlotItem>& listOverride, vector<AppearanceSlotRequest>& inoutListSlot )
            {
                for ( const AppearanceSlotItem& slotOverride : listOverride )
                {
                    AppearanceSlotRequest* pSlot = VectorUtil::findBy<&AppearanceSlotRequest::_slot>( inoutListSlot, slotOverride._slot );
                    if ( pSlot == nullptr )
                    {
                        inoutListSlot.push_back( AppearanceSlotRequest{} );
                        pSlot        = &inoutListSlot.back();
                        pSlot->_slot = slotOverride._slot;
                    }
                    pSlot->_itemID        = slotOverride._itemID;
                    pSlot->_visibleVisual = hashed_string{};
                    pSlot->_state         = hashed_string{};
                }
            }

            /** @brief 부품 오브젝트 @p partName 을 만들고 그리는 컴포넌트 @p TComponent 를 붙입니다. 붙이지 못하면 오브젝트를 지우고 nullptr 입니다(부르는 쪽이 스폰하지 못했다고 알린다). */
            template <typename TComponent>
            static TComponent* createPartObject( GameObjectManager& manager, const hashed_string& partName )
            {
                GameObject* pObject    = manager.createGameObject( partName );
                TComponent* pComponent = pObject != nullptr ? pObject->addComponent<TComponent>() : nullptr;
                if ( pComponent == nullptr && pObject != nullptr )
                    manager.destroyGameObject( pObject );
                return pComponent;
            }

            /** @brief 소켓 부품 프리팹 @p asset 을 파생 오브젝트로 스폰하고 @p material 을 입히고(비면 프리팹의 것) 소켓 바인딩을 답니다. 에셋 서비스가 없거나 못 스폰하면 nullptr 입니다. */
            static GameObject* spawnSocketPrefab( GameObjectManager& manager, const hashed_string& asset, const hashed_string& material, const hashed_string& partName )
            {
                GameObject* const pObject = PrefabCache::spawnInScene( manager, asset.view(), SpawnLifetime::Derived, partName.c_str() );
                // 같은 메시를 머티리얼만 달리한 변형(`material` · `<MaterialVariant>`)이다.
                if ( pObject != nullptr && material.empty() == false )
                {
                    forEachMesh( *pObject, [&material]( MeshComponent& mesh )
                    { mesh.setMaterialPath( material.view() ); } );
                }
                if ( pObject != nullptr && pObject->getComponent<SocketAttachmentComponent>() == nullptr )
                    (void)pObject->addComponent<SocketAttachmentComponent>();
                return pObject;
            }

            /** @brief 메시에 머티리얼 값을 적용합니다. 메시 전용 인스턴스에 넣고, 없으면 메시의 머티리얼에서 새로 만듭니다. */
            static void applyParameter( MeshComponent& mesh, const ResolvedAppearance::MaterialValue& value )
            {
                MaterialInstance* pInstance = mesh.getOrCreateMaterialInstance(); // 표면 상태와 같은 인스턴스를 나눈다
                if ( pInstance == nullptr )
                    return;
                if ( value._shape == ResolvedMaterialShape::Scalar )
                    pInstance->setScalarParameter( value._name, value._value._x ); // 스칼라 매개변수에 float4 글을 쓰지 않는다
                else
                    pInstance->setVectorParameter( value._name, value._value );
            }
        };

        /** @brief 꾸민 모습(게임 선택 · 슬롯 덮어쓰기)을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). 조립 결과는 파생이라 걷지 않는다. */
        SW_COMPONENT_STATE_CODEC( CharacterAppearanceComponent )
    } // namespace

    /**
     * @struct CharacterAppearanceMeshBuild
     * @brief 워커에서 짓는 조립 하나입니다 — 게임 스레드가 입력을 채워 내고(`MeshAssembly::startBuild`), 워커가 굽고 · 합치고 · LOD 를 만들며(`run`), 끝나면 게임 스레드가 건다(`applyMeshAssembly`).
     * @details 워커는 컴포넌트 · 게임 서브시스템을 보지 않는다(디바이스는 `MeshCache` 가 잠그고 내준다) — 캐시 읽기 · 쓰기와 LOD 표 찾기는 게임 스레드가 한다. 메시 · 피팅 데이터는 쥔 참조로 살아 있다.
     *          새 조립이 이것을 버려도 태스크가 자기 참조를 쥐어 끝까지 돌고 결과는 버려진다.
     */
    struct CharacterAppearanceMeshBuild
    {
        // 입력(게임 스레드가 채운다)
        CatalogKey<CharacterAppearanceDef>   _presetID{};
        ResolvedAppearance                   _resolved{};          ///< 체형 모프를 더한 해석
        vector<AppearanceMeshPart>           _listPart{};          ///< 로드 순서(몸이 먼저). 포인터는 아래 쥔 메시 · 피팅 데이터를 가리킨다
        vector<shared_ptr<Mesh>>             _listSource{};        ///< 로드마다 원본 메시
        vector<IdentityToken>                _listSourceContent{}; ///< 키(`_bakeKey`)에 섞은 원본 내용 토큰 — 캐시 항목이 들어 키의 주소가 다른 원본에 다시 쓰이지 않는다
        vector<shared_ptr<const FitPartDef>> _listFit{};           ///< 로드마다 피팅 데이터(없으면 nullptr)
        vector<uint32>                       _listLoadPartIndex{}; ///< 로드마다 해석의 부품 번호
        vector<uint32>                       _listMergeLoad{};     ///< 합칠 로드 번호(몸이 먼저). 비면 합치지 않는다
        shared_ptr<const FitTables>          _tables{};
        CharacterBoneArray                   _bindBones{};
        const CharacterLODSettings*          _pLODSettings{ nullptr };
        TaskSubsystem*                       _pTasks{ nullptr }; ///< 부품마다 하는 용접 · 베이크를 나눠 돌릴 풀(게임 스레드가 찾아 둔다)
        uint64                               _bakeKey{ 0 };
        uint64                               _mergedKey{ 0 };
        int32                                _bodyPart{ constant::InvalidIndex::kInt32 };
        bool                                 _bPreview{ false };
        bool                                 _bBakeCached{ false }; ///< 굽지 않는다 — 구운 메시를 캐시에서 받았거나, 캐시의 합친 메시가 모든 부품을 담아 걸 구운 메시가 없다(`_listBaked` 가 모두 nullptr)
        // 입력이자 결과
        string                   _report{};    ///< 읽기 · 굽기 실패의 까닭
        vector<shared_ptr<Mesh>> _listBaked{}; ///< 로드마다 베이크한 사본(원본을 그리면 nullptr)
        shared_ptr<Mesh>         _merged{};    ///< 캐시에서 받았거나 합친 메시. 합치지 않거나 못 했으면 nullptr
        // 결과(워커가 채운다)
        FitResult             _fitResult{};          ///< 미리보기가 푼 피팅 결과
        vector<MeshMergePart> _listMergePart{};      ///< `_listMergeLoad` 마다 병합 조각 — 몸 유닛 · 구간 컴포넌트가 이름을 읽는다
        bool                  _bBakeBuilt{ false };  ///< 이번에 구웠다(캐시에 남긴다)
        bool                  _bMergeBuilt{ false }; ///< 이번에 합쳤다(캐시에 남긴다)
        atomic<bool>          _bDone{ false };

        /** @brief 워커에서 굽고 합치고 LOD 를 만듭니다(끝나면 태스크가 `_bDone` 을 건다). */
        void run();
        /**
         * @brief 이번에 지은 메시 가운데 그릴 것의 GPU 버퍼를 워커에서 만듭니다(`run` 뒤, `_bDone` 앞 — 그 뒤에는 게임 스레드가 메시를 캐시로 나눈다).
         * @details 캐시에서 받은 메시는 이미 남이 그리고, 공유 원본은 로드 워커가 표에 넣기 전에 만들었으므로(`MeshAssembly::request`) 만지지 않는다. 합친 메시에 든 부품은 걸리지 않으므로(`applyUnitMeshes`) 만들지 않는다.
         */
        void initMeshRHI() const;
    };

    void CharacterAppearanceMeshBuild::initMeshRHI() const
    {
        SW_PROFILE_SCOPE( "Appearance.MeshBuild.initRHI" );
        if ( _bMergeBuilt )
            MeshCache::initRHIOnWorker( *_merged );
        if ( _bBakeBuilt == false )
            return;
        for ( size_t index = 0; index < _listBaked.size(); ++index )
        {
            const bool bMerged = _merged != nullptr && VectorUtil::contains( _listMergeLoad, static_cast<uint32>( index ) );
            if ( bMerged == false && _listBaked[index] != nullptr )
                MeshCache::initRHIOnWorker( *_listBaked[index] );
        }
    }

    void CharacterAppearanceMeshBuild::run()
    {
        SW_PROFILE_SCOPE( "Appearance.MeshBuild" );
        if ( _report.empty() && _bBakeCached == false )
        {
            SW_PROFILE_SCOPE( "Appearance.MeshBuild.assemble" );
            _bBakeBuilt = AppearanceMeshPart::assemble( _pTasks, _resolved, _listPart, _tables.get(), _bindBones, _listBaked, _report, _bPreview ? &_fitResult : nullptr );
        }
        if ( _listBaked.size() != _listPart.size() )
        {
            SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceMeshesDrawnUnbaked", "Appearance '%#' meshes are drawn unbaked: %#", _presetID.c_str(), _report.c_str() );
            _listBaked.assign( _listPart.size(), nullptr );
        }
        // 합칠 부품의 메시는 베이크한 사본(없으면 원본)이다. 읽지 못한 메시가 있으면 합치지 않는다 — 읽기 오류는 이미 알렸다(몸 원본만 그려진다).
        vector<CharacterLODSectionRule> listLODRule;
        for ( const uint32 loadIndex : _listMergeLoad )
        {
            const shared_ptr<Mesh>& mesh      = _listBaked[loadIndex] != nullptr ? _listBaked[loadIndex] : _listSource[loadIndex];
            const uint32            partIndex = _listLoadPartIndex[loadIndex];
            const ResolvedPart&     part      = _resolved._listPart[partIndex];
            if ( mesh == nullptr )
            {
                SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceCannotMergeParts", "Appearance '%#' cannot merge parts - part '%#' has no mesh", _presetID.c_str(), part._partName.c_str() );
                _listMergePart.clear();
                _merged.reset();
                return;
            }
            _listMergePart.push_back( AppearanceMeshPart::makeMergePart( part, *mesh, static_cast<int32>( partIndex ) == _bodyPart ) );
            AppearanceMeshPart::appendLODRules( part, _listMergePart.back(), listLODRule );
        }
        if ( _merged != nullptr || _listMergePart.empty() )
            return;
        // 같은 차림은 합친 메시(LOD 포함)를 캐시로 나눈다.
        SW_PROFILE_SCOPE( "Appearance.MeshBuild.merge" );
        expected<shared_ptr<Mesh>> merged = AppearanceMeshPart::mergeParts( _listMergePart, *_pLODSettings, listLODRule );
        if ( merged.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CharacterAppearance.AppearancePartsDrawnUnmerged", "Appearance '%#' parts are drawn unmerged: %#", _presetID.c_str(), merged.error() );
            _listMergePart.clear();
            return;
        }
        _merged      = std::move( *merged );
        _bMergeBuilt = true;
    }

    CharacterAppearanceComponent::BodySurface::BodySurface()
        : _state{}
        , _binding{}
        , _loadedChannels{}
        , _uploadedRevision{ constant::InvalidIndex::kUint64 }
        , _fitRegionCount{ 0 }
    {
    }

    void CharacterAppearanceComponent::BodySurface::rebuild( const AssetRef<SurfaceChannelTable>& channels, uint32 fitRegionCount, uint32 partCount, const CatalogKey<CharacterAppearanceDef>& presetID )
    {
        if ( channels.empty() )
        {
            if ( isActive() )
                clear();
            return;
        }
        // 부품 칸이 늘면 다시 만든다(마스크가 부품 번호별이라 늘리는 길이 없다). 같은 파일 · 같은 영역 수 · 충분한 부품 칸이면 값을 지킨다 — 장비를 바꿔도 젖음 · 피가 사라지지 않게.
        const bool bSameData = channels == _loadedChannels && _fitRegionCount == fitRegionCount;
        const bool bFits     = isActive() && _state.getPartCount() >= partCount;
        if ( bSameData && bFits )
            return;
        // 채널 표는 공유 캐시의 한 벌이다 — 캐릭터마다 다시 읽지 않는다(표면 상태는 만들 때 표를 복사해 든다).
        const shared_ptr<const SurfaceChannelTable> pChannels = SharedAssetCache<SurfaceChannelTable>::load( channels ).snapshot();
        if ( pChannels == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceSurfaceChannelsCould", "Appearance '%#' surface channels '%#' could not be read - the surface state stays off", presetID.c_str(), channels.c_str() );
            clear();
            return;
        }
        _binding.releaseTextures();
        // 피팅 표가 없는 몸도 영역 하나(몸 전체)를 둔다 — 영역이 0 이면 젖음 · 눈 · 홍조를 쓸 칸이 없다
        _state.initialize( *pChannels, MathUtil::max( fitRegionCount, 1u ), partCount );
        _loadedChannels   = channels.path();
        _fitRegionCount   = fitRegionCount;
        _uploadedRevision = constant::InvalidIndex::kUint64;
    }

    void CharacterAppearanceComponent::BodySurface::clear()
    {
        _binding.releaseTextures();
        _state = CharacterSurfaceState{};
        _loadedChannels.clear();
        _fitRegionCount   = 0;
        _uploadedRevision = constant::InvalidIndex::kUint64;
    }

    void CharacterAppearanceComponent::BodySurface::requestUpload()
    {
        _uploadedRevision = constant::InvalidIndex::kUint64;
    }

    bool CharacterAppearanceComponent::BodySurface::tryUpload( uint64 ownerKey, uint32 partIndex, MeshComponent& mesh )
    {
        MaterialInstance* pInstance = mesh.getOrCreateMaterialInstance();
        if ( pInstance == nullptr )
            return false;
        _binding.applyValues( _state, *pInstance );
        _binding.applyMasks( ownerKey, _state, partIndex, *pInstance );
        return true;
    }

    CharacterAppearanceComponent::BodyShape::BodyShape()
        : _proportion{}
        , _listMorph{}
        , _listRuntimeValue{}
        , _shapeSet{}
        , _reload{}
        , _footLift{ 0.0f }
    {
    }

    bool CharacterAppearanceComponent::BodyShape::setRuntimeValue( const hashed_string& channel, float32 value )
    {
        BodyShapeValue* pValue = VectorUtil::findBy<&BodyShapeValue::_axis>( _listRuntimeValue, channel );
        if ( pValue == nullptr )
        {
            _listRuntimeValue.push_back( BodyShapeValue{ channel, value } );
            return true;
        }
        const bool bChanged = pValue->_value != value;
        pValue->_value      = value;
        return bChanged;
    }

    optional<float32> CharacterAppearanceComponent::BodyShape::findRuntimeValue( const hashed_string& channel ) const
    {
        const BodyShapeValue* pValue = VectorUtil::findBy<&BodyShapeValue::_axis>( _listRuntimeValue, channel );
        return pValue != nullptr ? optional<float32>{ pValue->_value } : nullopt;
    }

    void CharacterAppearanceComponent::BodyShape::evaluate( const ResolvedAppearance& resolved, int32 bodyPart, const SkeletalMeshComponent& body, const CatalogKey<CharacterAppearanceDef>& presetID )
    {
        _proportion.clear();
        _listMorph.clear();
        _shapeSet                      = nullptr;
        const ResolvedPart* pBodyPart  = bodyPart >= 0 ? &resolved._listPart[static_cast<size_t>( bodyPart )] : nullptr;
        const bool          bHasShapes = pBodyPart != nullptr && pBodyPart->_bodyShapes.empty() == false;
        if ( bHasShapes )
        {
            _shapeSet = SharedAssetCache<BodyShapeSet>::load( pBodyPart->_bodyShapes.view() );
            _reload.markSeen();
            if ( _shapeSet == nullptr )
                SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceBodyShapesCould", "Appearance '%#' body shapes '%#' could not be read - the body keeps its proportions", presetID.c_str(), pBodyPart->_bodyShapes.c_str() );
        }
        vector<BodyShapeValue> listValue;
        for ( const ResolvedAppearance::ResolvedBoneProportion& proportion : resolved._listBoneProportion )
        {
            if ( proportion._owner.empty() == false )
                continue; // 다른 주인(장비)의 본 비율은 그 주인의 부품이 다룬다
            // 부품 머티리얼이 받은 채널(`<ChannelMaterial>`, 예: 머리카락 길이)은 이 스켈레톤이 축으로 적지 않았으면 몸 축이 아니므로 체형 축 데이터 없이도 닿는다.
            const bool bMaterialOnly = VectorUtil::contains( resolved._listMaterialChannel, proportion._name ) && ( _shapeSet == nullptr || _shapeSet->findAxis( proportion._name ) == nullptr );
            if ( bMaterialOnly == false )
                listValue.push_back( BodyShapeValue{ proportion._name, proportion._value } );
        }
        for ( const BodyShapeValue& runtime : _listRuntimeValue )
        {
            BodyShapeValue* pValue = VectorUtil::findBy<&BodyShapeValue::_axis>( listValue, runtime._axis );
            if ( pValue != nullptr )
                pValue->_value += runtime._value;
            else
                listValue.push_back( runtime );
        }
        if ( bHasShapes == false && listValue.empty() == false )
            SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceDrivesBodyShape", "Appearance '%#' drives %# body shape axes but its body part has no 'bodyShapes' - the sliders do nothing", presetID.c_str(), static_cast<uint32>( listValue.size() ) );
        _footLift = 0.0f;
        if ( _shapeSet != nullptr )
        {
            ValidationContext issues;
            if ( _shapeSet->evaluate( vector_reference<const BodyShapeValue>( listValue.data(), listValue.size() ), _listMorph, _proportion, issues ) == false )
                SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceBodyShapeAxes", "Appearance '%#' body shape axes: %#", presetID.c_str(), issues.joinMessages().c_str() );
            _footLift = _shapeSet->computeFootLift( vector_reference<const BodyShapeValue>( listValue.data(), listValue.size() ) );
        }
        // 암묵 스켈레톤은 몸을 입기 전이다 — 몸 스켈레톤이 정해진 뒤에만 견준다.
        if ( body.hasDataSkeleton() )
            (void)_proportion.validateBones( body.getSkeleton(), presetID.key().view() ); // 없는 본은 오류로 남았다. 있는 본의 비율은 그대로 건다
    }

    CharacterAppearanceComponent::MeshAssembly::MeshAssembly()
        : _listLoad{}
        , _tablesLoad{}
        , _build{}
        , _lastFitResult{}
        , _tablesReload{}
        , _partReload{}
        , _fitResultRevision{ 0 }
        , _bPending{ SW_FALSE }
        , _bStepQueued{ SW_FALSE }
        , _bBakedApplied{ SW_FALSE }
        , _bMergedApplied{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    bool CharacterAppearanceComponent::MeshAssembly::isLoading() const
    {
        return _tablesLoad.isLoading() || ContainerUtil::containsIf( _listLoad, []( const PartLoad& load )
        { return load._mesh.isLoading() || load._fit.isLoading(); } );
    }

    bool CharacterAppearanceComponent::MeshAssembly::isStale() const
    {
        if ( _listLoad.empty() )
            return false;
        return _tablesReload.isStale() || _partReload.isStale() || ContainerUtil::containsIf( _listLoad, []( const PartLoad& load )
        {
            const shared_ptr<Mesh> mesh = load._mesh.get();
            return mesh != nullptr && mesh->getContentID() != load._sourceContentID;
        } );
    }

    void CharacterAppearanceComponent::MeshAssembly::cancel()
    {
        _listLoad.clear();
        _tablesLoad.reset();
        _build.reset();
        _bPending    = SW_FALSE;
        _bStepQueued = SW_FALSE;
    }

    void CharacterAppearanceComponent::MeshAssembly::request( const ResolvedAppearance& resolved, int32 bodyPart, const vector<uint32>& listPartIndex, const CatalogKey<CharacterAppearanceDef>& presetID )
    {
        cancel();
        const ResolvedPart& body = resolved._listPart[static_cast<size_t>( bodyPart )];
        if ( body._fitTables.empty() == false )
            _tablesLoad = SharedAssetCache<FitTables>::request( body._fitTables.view() );
        for ( const uint32 partIndex : listPartIndex )
        {
            const ResolvedPart& part = resolved._listPart[partIndex];
            PartLoad            load;
            load._partIndex = partIndex;
            // 조립이 정점을 굽고 합친다. 피팅이 없는 원본은 합치지 않는 캐릭터가 그대로 그리고, 피팅이 있는 원본은 구운 사본만 그린다.
            load._mesh = part._fit.empty() ? MeshCache::requestDrawnSource( part._asset.view() ) : MeshCache::request( part._asset.view(), MeshCPUAccess::Keep );
            // 피팅은 몸 스켈레톤의 바인드 공간에서 풀므로 다른 스켈레톤의 부품은 피팅하지 않는다(데이터 오류로 알린다).
            const bool bForeignSkeleton = part._skeleton.empty() == false && part._skeleton != body._skeleton;
            if ( part._fit.empty() == false && bForeignSkeleton )
                SW_LOG_ERROR_ID( "CharacterAppearance.AppearancePartFitData", "Appearance '%#' part '%#' has fit data but its own skeleton '%#' - it is drawn unfitted", presetID.c_str(), part._partName.c_str(), part._skeleton.c_str() );
            else if ( part._fit.empty() == false )
                load._fit = SharedAssetCache<FitPartDef>::request( part._fit.view() );
            _listLoad.push_back( std::move( load ) );
        }
        _bPending = SW_TRUE;
    }

    void CharacterAppearanceComponent::MeshAssembly::startBuild( const ResolvedAppearance& resolved, int32 bodyPart, const vector<RigNamedWeight>& listShapeMorph, const CharacterBoneArray& bindBones,
                                                                 const vector<uint32>& listMergePart, bool bPreview, const CatalogKey<CharacterAppearanceDef>& presetID )
    {
        SW_PROFILE_SCOPE( "GT.Appearance.meshBuild.start" );
        using Internal                                       = CharacterAppearanceComponentInternal;
        const shared_ptr<CharacterAppearanceMeshBuild> build = make_shared<CharacterAppearanceMeshBuild>();
        CharacterAppearanceMeshBuild&                  job   = *build;
        job._presetID                                        = presetID;
        job._resolved                                        = resolved;
        // 체형 축이 정한 몸 모프(주인이 빈 모프)를 해석의 모프에 더해 굽는다. 같은 이름이 해석에 있으면 해석의 것이 이긴다(데이터가 직접 정한 값).
        for ( const RigNamedWeight& shapeMorph : listShapeMorph )
        {
            bool bDeclared = false;
            for ( const ResolvedAppearance::Morph& morph : job._resolved._listMorph )
            {
                bDeclared = bDeclared || ( morph._owner.empty() && morph._name == shapeMorph._name );
            }
            if ( bDeclared == false )
                job._resolved._listMorph.push_back( ResolvedAppearance::Morph{ hashed_string{}, shapeMorph._name, shapeMorph._weight } );
        }
        // 읽기 실패는 데이터 오류다 — 어느 것인지 알리고 원본을 그린다(베이크한 것과 원본이 섞인 차림을 만들지 않는다).
        if ( _tablesLoad.hasFailed() )
            AppearanceMeshPart::appendReport( job._report, "fit tables: %#", _tablesLoad.getError().c_str() );
        for ( PartLoad& load : _listLoad )
        {
            const ResolvedPart&                part = job._resolved._listPart[load._partIndex];
            shared_ptr<Mesh>                   mesh = load._mesh.get();
            const shared_ptr<const FitPartDef> fit  = load._fit.get();
            if ( load._fit.hasFailed() || mesh == nullptr )
                AppearanceMeshPart::appendReport( job._report, "part '%#' mesh or fit data could not be read", part._partName.c_str() );
            load._sourceContentID = mesh != nullptr ? mesh->getContentID() : IdentityToken{};
            job._listSourceContent.push_back( load._sourceContentID );
            job._listPart.push_back( AppearanceMeshPart{ part._partName, part._owner, mesh.get(), fit.get() } );
            job._listSource.push_back( std::move( mesh ) );
            job._listFit.push_back( fit );
            job._listLoadPartIndex.push_back( load._partIndex );
        }
        _tablesReload.markSeen();
        _partReload.markSeen();
        // 같은 차림이면 이미 베이크한 것을 나눈다. 키는 메시에 들어가는 해석(메시 해시) · 체형 모프 · 부품 · 원본 내용 · 데이터 판이다.
        // 메시 해시는 체형 모프를 더하기 전에 셌으므로 체형 축을 다시 읽어 모프만 바뀌어도 옛 메시를 받지 않게 따로 섞는다.
        Hasher shapeHash{};
        for ( const RigNamedWeight& shapeMorph : listShapeMorph )
        {
            shapeHash.add( shapeMorph._name ).add( shapeMorph._weight );
        }
        job._bakeKey = Hash::compute<HashAlgorithm::Local>( job._resolved._meshHash, shapeHash.finish(), _tablesReload.getSeenCount() + _partReload.getSeenCount() );
        for ( const PartLoad& load : _listLoad )
        {
            job._bakeKey = Hash::compute<HashAlgorithm::Local>( job._bakeKey, load._partIndex, load._sourceContentID.getKey() ); // 키는 토큰 주소 — 캐시 항목이 토큰을 들어 겹치지 않는다
        }
        job._tables    = _tablesLoad.isValid() ? _tablesLoad.get() : nullptr;
        job._bindBones = bindBones;
        job._pTasks    = GameInstanceSubsystem::findSubsystem<TaskSubsystem>();
        // 미리보기 입히기는 피팅 결과를 창에 보이므로 구운 메시 캐시를 건너뛰고 늘 푼다(같은 차림이 캐시된 메시를 나누면 푼 결과가 없다).
        job._bPreview    = bPreview;
        job._bBakeCached = job._report.empty() && job._bPreview == false && AppearanceBakedMeshCache::tryGet( job._bakeKey, job._listBaked );
        // 합칠 것: 몸이 먼저(로드 0), 그 뒤 합치는 부품(로드 순서). 같은 차림이면 합친 메시도 나눈다(구운 메시와 같은 키에 값을 섞은 키).
        for ( size_t index = 0; index < _listLoad.size(); ++index )
        {
            if ( VectorUtil::contains( listMergePart, _listLoad[index]._partIndex ) )
                job._listMergeLoad.push_back( static_cast<uint32>( index ) );
        }
        job._mergedKey = Hash::compute<HashAlgorithm::Local>( job._bakeKey, Internal::kMergedMeshKeySalt );
        vector<shared_ptr<Mesh>> listCached;
        const bool               bCached = job._listMergeLoad.empty() == false && AppearanceBakedMeshCache::tryGet( job._mergedKey, listCached );
        if ( bCached && listCached.size() == 1 )
            job._merged = listCached[0];
        // 구운 항목은 그리는 쪽이 없어 합친 항목보다 먼저 예산에서 빠진다. 모든 부품이 합친 메시에 들었으면 걸 때 구운 메시를 읽지 않으므로(`applyUnitMeshes`) 다시 굽지 않는다.
        const bool bEveryPartMerged = job._merged != nullptr && job._listMergeLoad.size() == job._listPart.size();
        const bool bBakeUnused      = bEveryPartMerged && job._bBakeCached == false && job._bPreview == false && job._report.empty();
        if ( bBakeUnused )
        {
            job._listBaked.assign( job._listPart.size(), nullptr );
            job._bBakeCached = true;
        }
        // 같은 차림을 짓는 중이면 그것을 나눈다(결과가 같다). 미리보기는 나누지 않는다 — 걸 때 피팅 결과를 옮겨 간다. 읽기 오류도 나누지 않는다(차림마다 알린다).
        CharacterAppearanceInFlightTable* const  pInFlight = GameInstanceSubsystem::findSubsystem<CharacterAppearanceInFlightTable>();
        const bool                               bShares   = pInFlight != nullptr && job._bPreview == false && job._report.empty();
        const uint64                             buildKey  = job._listMergeLoad.empty() ? job._bakeKey : job._mergedKey;
        shared_ptr<CharacterAppearanceMeshBuild> inFlight;
        if ( bShares )
        {
            const auto found = pInFlight->_mapBuild.find( buildKey );
            inFlight         = found != pInFlight->_mapBuild.end() ? found->second.lock() : nullptr;
        }
        if ( inFlight != nullptr )
        {
            _build = std::move( inFlight );
            return;
        }
        job._bodyPart     = bodyPart;
        job._pLODSettings = &CharacterLODSettings::getLoaded( GameInstanceSubsystem::getSubsystem<EngineDefaultAssetsSubsystem>() ); // 엔진 서브시스템을 읽으므로 게임 스레드에서 한 번
        _build            = build;
        if ( bShares )
        {
            unordered_map<uint64, weak_ptr<CharacterAppearanceMeshBuild>>& mapInFlight = pInFlight->_mapBuild;
            for ( auto it = mapInFlight.begin(); it != mapInFlight.end(); )
            {
                it = it->second.expired() ? mapInFlight.erase( it ) : std::next( it );
            }
            mapInFlight[buildKey] = build;
        }
        // 언리얼 Mutable 처럼 메시 짓기는 워커에서 한다(마을 사람 하나에 수십 ms). 결정적 실행은 이 자리에서 짓는다(`AssetManager::LoadJobGroup::launchLoadJob`).
        GameInstanceSubsystem::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "AppearanceMeshBuild", SW_DELEGATE_LAMBDA( TaskDelegate, [build]()
        {
            build->run();
            build->initMeshRHI();
            build->_bDone.store( true, std::memory_order_release );
        } ) );
    }

    bool CharacterAppearanceComponent::MeshAssembly::tryQueueStep()
    {
        if ( _bPending == SW_FALSE || _bStepQueued == SW_TRUE )
            return false;
        const bool bReady = _build != nullptr ? _build->_bDone.load( std::memory_order_acquire ) : isLoading() == false;
        if ( bReady )
            _bStepQueued = SW_TRUE;
        return bReady;
    }

    bool CharacterAppearanceComponent::MeshAssembly::takeQueuedStep()
    {
        const bool bQueued = _bStepQueued == SW_TRUE;
        _bStepQueued       = SW_FALSE;
        return bQueued;
    }

    shared_ptr<CharacterAppearanceMeshBuild> CharacterAppearanceComponent::MeshAssembly::takeBuild()
    {
        _bPending                                      = SW_FALSE;
        shared_ptr<CharacterAppearanceMeshBuild> build = std::move( _build );
        CharacterAppearanceMeshBuild&            job   = *build;
        // 캐시는 게임 스레드에서 채운다(워커는 서브시스템을 보지 않는다).
        if ( job._bBakeBuilt && job._bPreview )
        {
            _lastFitResult = make_shared<FitResult>( std::move( job._fitResult ) );
            ++_fitResultRevision;
        }
        else if ( job._bBakeBuilt )
        {
            AppearanceBakedMeshCache::store( job._bakeKey, job._listBaked, job._listSource, job._listSourceContent );
        }
        if ( job._bMergeBuilt )
            AppearanceBakedMeshCache::store( job._mergedKey, { job._merged }, job._listSource, job._listSourceContent );
        return build;
    }

    CharacterAppearanceComponent::ReleasedPartList::ReleasedPartList()
        : _listEntry{}
    {
    }

    bool CharacterAppearanceComponent::SpawnedPart::matches( const ResolvedPart& part ) const
    {
        const bool bSameLook = part._asset == _asset && part._material == _material && part._renderFlags == _renderFlags;
        return bSameLook && part._owner == _owner && part._partName == _partName;
    }

    void CharacterAppearanceComponent::ReleasedPartList::add( const GameObjectManager& manager, const SpawnedPart& spawned, float32 breakStrain )
    {
        VectorUtil::removeIf( _listEntry, [&manager]( const Entry& released )
        { return manager.resolveGameObject( released._object ) == nullptr; } );
        _listEntry.push_back( Entry{ spawned._object, spawned._partName, spawned._asset, spawned._material, float4x4::Identity, breakStrain, spawned._renderFlags } );
    }

    void CharacterAppearanceComponent::ReleasedPartList::collectLive( const GameObjectManager& manager, vector<Entry>& outListEntry ) const
    {
        outListEntry.clear();
        for ( const Entry& released : _listEntry )
        {
            const GameObject*     pObject = manager.resolveGameObject( released._object );
            const SceneComponent* pScene  = pObject != nullptr && pObject->isPendingDestroy() == false ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                continue; // 누가 지웠다 — 정체도 함께 끝난다
            Entry live  = released;
            live._world = pScene->getWorldMatrix();
            outListEntry.push_back( live );
        }
    }

    void CharacterAppearanceComponent::ReleasedPartList::restore( GameObjectManager* pManager, vector<Entry>&& listEntry, const CatalogKey<CharacterAppearanceDef>& presetID )
    {
        _listEntry = std::move( listEntry );
        for ( Entry& released : _listEntry )
        {
            released._object    = GameObjectHandle{};
            GameObject* pObject = pManager != nullptr ? CharacterAppearanceComponentInternal::spawnSocketPrefab( *pManager, released._asset, released._material, released._partName ) : nullptr;
            if ( pObject == nullptr )
            {
                if ( pManager != nullptr )
                    SW_LOG_WARNING_ID( "CharacterAppearance.ReleasedPartNotRestored", "Appearance '%#' fallen part '%#' (%#) could not be spawned again", presetID.c_str(), released._partName.c_str(), released._asset.c_str() );
                continue;
            }
            pObject->setTransient( true ); // 놓은 부품도 상태(이 컴포넌트)에서 다시 세운다
            SocketAttachmentComponent* pBinding = pObject->getComponent<SocketAttachmentComponent>();
            if ( pBinding != nullptr && pBinding->resumeReleasedPhysics( released._world ) )
            {
                released._object = pObject->getHandle();
                if ( released._renderFlags.has_value() )
                {
                    CharacterAppearanceComponentInternal::forEachMesh( *pObject, [&released]( MeshComponent& mesh )
                    { mesh.setRenderFlags( *released._renderFlags ); } );
                }
                // shortcut: 조각의 자리는 싣지 않아 부품이 있던 자리에서 다시 조각난다, 조각 자리를 되돌려야 하면 파괴 컴포넌트의 스냅숏을 여기 싣는다.
                if ( released._breakStrain > 0.0f )
                    CharacterAppearanceComponentInternal::breakReleasedPart( *pObject, released._partName, released._breakStrain, 0.0f, presetID );
                continue;
            }
            SW_LOG_WARNING_ID( "CharacterAppearance.ReleasedPartNoBody", "Appearance '%#' fallen part '%#' has no physics body to resume - removed", presetID.c_str(), released._partName.c_str() );
            pManager->destroyGameObject( pObject );
        }
    }

    void CharacterAppearanceComponent::ReleasedPartList::destroyAll( GameObjectManager* pManager )
    {
        for ( const Entry& released : _listEntry )
        {
            if ( pManager != nullptr )
                pManager->destroyGameObject( released._object );
        }
        _listEntry.clear();
    }

    CharacterAppearanceComponent::SocketPose::SocketPose()
        : _bindBones{}
        , _bones{}
        , _captureBones{}
        , _revision{ constant::InvalidIndex::kUint64 }
        , _bCaptured{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    bool CharacterAppearanceComponent::SocketPose::isStale( const SkeletalMeshComponent& body ) const
    {
        return _bCaptured == SW_TRUE || body.getModelSpaceRevision() != _revision;
    }

    void CharacterAppearanceComponent::SocketPose::rebind( const SkeletalMeshComponent& body )
    {
        CharacterPoseUtil::makeBindBones( body.getSkeleton(), _bindBones );
        _bones        = _bindBones;
        _captureBones = _bindBones;                            // 맞바꾸는 짝이라 바인드 로컬도 같아야 한다
        (void)CharacterPoseUtil::copyUnitPose( body, _bones ); // 포즈가 아직 없으면 바인드 본 그대로 소켓을 계산한다
        _bCaptured = SW_FALSE;                                 // 마무리 중의 콜백이 다시 입히면 그 전의 캡처는 버린다
        _revision  = constant::InvalidIndex::kUint64;          // 부품 · 소켓 표가 바뀌었다 — 본이 그대로여도 다음 마무리가 한 번 다시 놓는다
    }

    void CharacterAppearanceComponent::SocketPose::capture( const SkeletalMeshComponent& body )
    {
        // 본이 지난번 뜬 뒤로 그대로면 본 수만큼의 복사를 하지 않는다. 번호는 뜬 자리에서 적는다 — 마무리 전에 남이 포즈를 고치면 다음 프레임이 다시 뜬다.
        const uint64 revision = body.getModelSpaceRevision();
        if ( revision == _revision )
            return;
        _bCaptured = CharacterPoseUtil::copyUnitPose( body, _captureBones ) ? SW_TRUE : SW_FALSE;
        if ( _bCaptured == SW_TRUE )
            _revision = revision;
    }

    bool CharacterAppearanceComponent::SocketPose::resolve( const SkeletalMeshComponent& body )
    {
        if ( _bCaptured == SW_TRUE )
        {
            std::swap( _bones, _captureBones );
            _bCaptured = SW_FALSE;
            return true;
        }
        // 번호가 같으면(따로 선 몸) 뜬 본으로 자리만 다시 잡는다.
        const uint64 revision = body.getModelSpaceRevision();
        if ( revision == _revision )
            return true;
        if ( CharacterPoseUtil::copyUnitPose( body, _bones ) == false )
            return false;
        _revision = revision;
        return true;
    }

    // ------------------------------------------------------------------------------
    // 컴포넌트
    // ------------------------------------------------------------------------------
    void CharacterAppearanceComponent::captureSocketPose( const SkeletalMeshComponent& body )
    {
        _socketPose.capture( body );
        if ( hasBodySocketPart() == false )
            (void)_socketPose.resolve( body ); // 몸에 포즈가 아직 없으면 바인드 본이 그대로 답이다
    }

    bool CharacterAppearanceComponent::hasBodySocketPart() const
    {
        return ContainerUtil::containsIf( _listSpawnedPart, []( const SpawnedPart& spawned )
        { return spawned._bSocketPart == SW_TRUE && spawned._holderUnit == AppearanceSocketRig::kBodyUnit; } );
    }

    bool CharacterAppearanceComponent::isSocketRefreshNeeded( const SkeletalMeshComponent& body ) const
    {
        return hasBodySocketPart() && isSocketPlacementStale( body );
    }

    bool CharacterAppearanceComponent::isSocketPlacementStale( const SkeletalMeshComponent& body ) const
    {
        // 몸 메시가 주 컴포넌트와 따로면 부품 자리(`makeUnitToHolder`)는 본이 그대로여도 몸의 트랜스폼을 따라 바뀐다. 워커라 월드 행렬(더티 캐시)은 읽지 않는다.
        const bool bSeparateBody = getOwner().getPrimarySceneComponent() != &body;
        return _socketPose.isStale( body ) || bSeparateBody;
    }

    void CharacterAppearanceComponent::onSocketTaskMeshDetached( SkeletalMeshComponent& /*unit*/ )
    {
        _taskUnit = TComponentHandle<SkeletalMeshComponent>{};
    }

    AnimationPoseAccess CharacterAppearanceComponent::getProportionPoseAccess() const
    {
        return _bodyShape.getProportion().getEntries().empty() ? AnimationPoseAccess::ReadsOnly : AnimationPoseAccess::Writes;
    }

    void CharacterAppearanceComponent::runProportionPhase( AnimationPhase phase, SkeletalMeshComponent& unit, const AnimationFrameContext& /*context*/ )
    {
        if ( phase != AnimationPhase::Attachment || getProportionPoseAccess() == AnimationPoseAccess::ReadsOnly )
            return;
        _bodyShape.getProportion().applyToPose( unit.getSkeleton(), unit.getLocalPose() );
    }

    void CharacterAppearanceComponent::onProportionTaskMeshDetached( SkeletalMeshComponent& /*unit*/ )
    {
        _bProportionTask = SW_FALSE;
    }

    CharacterAppearanceComponent::CharacterAppearanceComponent( GameObject& owner )
        : Component{ owner }
        , _bodyShape{}
        , _dynamicsBodyMesh{}
        , _listDynamicsProportion{}
        , _rig{}
        , _socketCache{}
        , _state{}
        , _pEquipment{ nullptr }
        , _socketPose{}
        , _listSpawnedPart{}
        , _listOutgoingPart{}
        , _releasedParts{}
        , _listSlotOverride{}
        , _listHiddenSlot{}
        , _listRigUnit{}
        , _listDressedItem{}
        , _equipMontage{}
        , _equipResumeState{}
        , _listAppliedMaterialName{}
        , _taskUnit{}
        , _selection{}
        , _pPreviewDatabase{ nullptr }
        , _restore{}
        , _reloadSubscription{}
        , _firstPersonSubscription{}
        , _meshAssembly{}
        , _assembleCount{ 0 }
        , _checkedReloadEpoch{ 0 }
        , _bodyPart{ constant::InvalidIndex::kInt32 }
        , _bPartsVisible{ SW_TRUE }
        , _bMergeParts{ SW_FALSE }
        , _bAssembleScheduled{ SW_FALSE }
        , _bStarted{ SW_FALSE }
        , _bProportionTask{ SW_FALSE }
        , _bPartsStripped{ SW_FALSE }
        , _bSelectionSet{ SW_FALSE }
        , _bSeenInFirstPerson{ SW_FALSE }
        , _bJobQueued{ SW_FALSE }
        , _assembleSplit{ AppearanceAssembleSplit::None }
        , _surface{}
        , _skinBake{}
        , _assembledKey{}
    {
    }

    CharacterAppearanceComponent::~CharacterAppearanceComponent() = default;

    void CharacterAppearanceComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        (void)_restore.open( *this ); // 세이브가 실은 게임 선택 · 슬롯 덮어쓰기를 조립 전에 건다(조립은 아래 한 번)
        _bStarted = SW_TRUE;
        setCanEverTick( true ); // 다시 시작(끝낸 뒤)해도 첫 틱이 할 일을 본다
        // 핫 리로드: 외형 데이터를 다시 읽으면(`AppearanceDatabase::reloadFromFolder`) 다시 조립한다 — 상태가 데이터 버전으로 다시 해석한다.
        AppearanceDatabase* pDatabase = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
        if ( pDatabase != nullptr )
            _reloadSubscription = pDatabase->registerReloaded( SW_DELEGATE_METHOD( Delegate<void()>, &CharacterAppearanceComponent::onAppearanceDataReloaded, this ) );
        // 선택 입히기(`applySelection` · `previewSelection`)도 시작한 뒤 같은 틱 길로 조립한다 — 미리보기 씬도 플레이하고 틱한다(언리얼 FPreviewScene).
        if ( _presetID.empty() == false || _bSelectionSet == SW_TRUE )
            requestAssemble();
    }

    void CharacterAppearanceComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bPartsStripped == SW_TRUE )
            requestAssemble( context ); // 풀에서 다시 켜졌는데 꺼낸 쪽이 입히지 않았다 — 지금 프리셋으로 입힌다(갓 스폰한 것의 `onBeginPlay` 와 같다)
        updateEquipMontage();
        // 풀에서 꺼내 다시 입는 것은 해석만 새것이고 부품이 아직 없을 수 있다(`AppearanceAssembleSplit::BodyAssembled`). 표면 · 피부 층은 부품까지 입은 뒤에 본다.
        if ( _assembleCount > 0 && _assembleSplit != AppearanceAssembleSplit::BodyAssembled )
        {
            if ( _surface.isActive() )
            {
                _surface.getState().update( context.getDeltaTime().count() ); // 감쇠한다. 바뀐 프레임에만 머티리얼로 올라간다
                // 부품은 다른 오브젝트의 메시라 머티리얼 올리기는 틱 뒤(같은 프레임)에 한다.
                if ( _surface.isUploadNeeded() )
                {
                    context.deferPostTickOnComponent( *this, []( CharacterAppearanceComponent& self, GameObjectManager& manager )
                    { self.applySurface( manager, false ); } );
                }
            }
            // 피부 층은 몸 메시를 건 뒤에 굽는다 — 걸기 전의 몸은 자리 머티리얼(알베도 없음)이라 굽기가 바탕이 없다고 멈췄다.
            if ( _meshAssembly.isAwaiting() == false )
                applySkinLayers();
        }
        if ( isTickNeeded() == false )
            setCanEverTick( false ); // 틱 뒤에 적용된다. 그 뒤의 틱 뒤 조립은 다시 켠다(`assemble`)
    }

    bool CharacterAppearanceComponent::isTickNeeded() const
    {
        const bool bMontagePlaying = _equipMontage.empty() == false;
        const bool bPartsPending   = _bPartsStripped == SW_TRUE || _meshAssembly.isAwaiting();
        if ( bPartsPending || bMontagePlaying )
            return true;
        if ( _assembleCount == 0 )
            return false;
        const bool bSkinBaked = _skinBake.getAppliedKey() != 0 || _skinBake.getPendingKey() != 0;
        return _surface.isActive() || bSkinBaked || _state.getResolved()._listSkinLayer.empty() == false;
    }

    bool CharacterAppearanceComponent::isReloadChecked( uint32 reloadEpoch ) const
    {
        // 시작 전 · 걷은 부품 · 조립한 적 없는 것은 다음 조립이 새 데이터를 읽는다.
        const bool bNeverAssembled = _assembleCount == 0 && _bAssembleScheduled == SW_FALSE;
        return _bStarted == SW_FALSE || _bPartsStripped == SW_TRUE || bNeverAssembled || _checkedReloadEpoch == reloadEpoch;
    }

    bool CharacterAppearanceComponent::updateReloadedAssets( uint32 reloadEpoch )
    {
        if ( isReloadChecked( reloadEpoch ) )
            return true;
        // 베이크한 메시를 기다리거나 걸기가 예약된 동안은 원본 내용 id 가 0 이라 낡음으로 보인다 — 대조하면 조립을 끝없이 다시 한다.
        if ( _bAssembleScheduled == SW_TRUE || _meshAssembly.isAwaiting() )
            return false;
        // 소켓 파일을 고치면 공유 캐시가 제자리에서 다시 읽는다 — 몸 소켓은 조립 때 덮어쓰기와 합쳐 사본으로 들었으므로 다시 조립해야 바뀐다.
        // 베이크한 메시도 원본 메시 · 피팅 표 · 피팅 데이터의 사본이라 같다.
        const bool bStale = _socketCache.isStale() || _bodyShape.isStale() || _meshAssembly.isStale();
        if ( bStale == false )
        {
            _checkedReloadEpoch = reloadEpoch;
            return true;
        }
        requestAssemble();
        return false;
    }

    void CharacterAppearanceComponent::onAppearanceDataReloaded()
    {
        // 게임 서비스의 다시 읽기다 — 미리보기 데이터로 입힌 것은 그 데이터가 아니다. 게임 선택(`applySelection`)은 프리셋 id 가 비어도 다시 조립한다.
        const bool bUsesGameData = _pPreviewDatabase == nullptr && ( _presetID.empty() == false || _bSelectionSet == SW_TRUE );
        if ( _bStarted == SW_TRUE && bUsesGameData )
            requestAssemble();
    }

    void CharacterAppearanceComponent::onEndPlay()
    {
        // 데이터베이스는 게임 서비스다 — 모듈을 내릴 때 서비스가 컴포넌트보다 먼저 사라질 수 있다. 그때는 구독이 이미 무효라 푸는 일이 없다.
        _reloadSubscription.reset();
        unregisterSocketTask();
        _surface.clear(); // 상태 값은 다음 시작에 다시 만든다
        {
            SkeletalMeshComponent* pBody = getOwner().getComponent<SkeletalMeshComponent>();
            _skinBake.release( pBody != nullptr ? pBody->getMaterialInstance().get() : nullptr ); // 구운 결과 · 번짐 텍스처를 놓는다(다음 시작에 다시 굽는다)
        }
        // 끝날 때 붙은 부품은 이미 이 오브젝트의 자식으로 함께 지울 예정이다 — 풀에 넣을 수 없다(넣으려면 `destroyOwnerStowingParts` 로 지운다).
        despawnParts();
        GameObjectManager* pManager = findMutableManager();
        _releasedParts.destroyAll( pManager );
        if ( pManager != nullptr )
            pManager->getPrimitiveRegistry().removeAssetWaiter( this );
        _meshAssembly.cancel();
        cancelScheduledAssemble(); // 줄에 선 조립은 끝난 오브젝트에 부품을 세우지 않는다
        _bStarted = SW_FALSE;
        _restore.close();
        Component::onEndPlay();
    }

    void CharacterAppearanceComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<AppearanceReloadSystem>();
        AppearanceJobSystem& jobs = manager.acquireFrameSystem<AppearanceJobSystem>();
        if ( _bAssembleScheduled == SW_TRUE )
            jobs.enqueue( *this ); // 앞 매니저의 줄에 선 채 옮겨 왔다
        _firstPersonSubscription = GameObjectEvents::listen<&CharacterAppearanceComponent::handleFirstPersonViewChanged>( *this, &GameObjectEvents::_firstPersonViewChanged );
    }

    void CharacterAppearanceComponent::onUnregister( GameObjectManager& manager )
    {
        manager.getPrimitiveRegistry().removeAssetWaiter( this );
        if ( _meshAssembly.isAwaiting() )
            _bAssembleScheduled = SW_TRUE; // 기다리던 메시를 버리면 물러나는 부품이 남고 새 부품은 숨은 채다 — 다시 등록한 뒤의 줄이 조립한다
        _meshAssembly.cancel();
        _assembledKey.reset(); // 메시 조립을 버렸다 — 다시 등록한 뒤의 조립은 처음부터 한다
        _firstPersonSubscription.reset();
        _bJobQueued    = SW_FALSE;                      // 줄은 매니저의 것이다 — 마지막 컴포넌트가 떠나면 줄도 사라진다
        _assembleSplit = AppearanceAssembleSplit::None; // 예약은 남긴다 — 다시 등록한 뒤의 줄이 처음부터 조립한다
        manager.releaseFrameSystem<AppearanceJobSystem>();
        manager.releaseFrameSystem<AppearanceReloadSystem>();
        Component::onUnregister( manager );
    }

    void CharacterAppearanceComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        const bool bAssembleProperty = propertyName == SW_PROPERTY_NAME( CharacterAppearanceComponent, _presetID ) || propertyName == SW_PROPERTY_NAME( CharacterAppearanceComponent, _seed ) || propertyName == SW_PROPERTY_NAME( CharacterAppearanceComponent, _bMergeParts );
        if ( _bStarted == SW_TRUE && bAssembleProperty )
            requestAssemble();
        GameObjectManager* pManager      = findMutableManager();
        const bool         bSurfaceReady = _bStarted == SW_TRUE && pManager != nullptr;
        if ( bSurfaceReady && propertyName == SW_PROPERTY_NAME( CharacterAppearanceComponent, _surfaceChannelsPath ) )
        {
            setCanEverTick( true ); // 새 채널은 틱이 감쇠시킨다
            rebuildSurface( _surface.getFitRegionCount() );
            applySurface( *pManager, true );
        }
    }

    void CharacterAppearanceComponent::setPreset( const hashed_string& presetID, uint32 seed )
    {
        _presetID         = CatalogKey<CharacterAppearanceDef>( presetID ); // 코드가 고른 프리셋(게임 모드의 스폰)
        _seed             = static_cast<int32>( seed );
        _bSelectionSet    = SW_FALSE; // 선택 길이 남아 있으면 프리셋 id 를 보지 않아 이 호출이 소리 없이 무시됐다
        _pPreviewDatabase = nullptr;
        if ( _bStarted == SW_TRUE )
            requestAssemble();
    }

    void CharacterAppearanceComponent::previewSelection( const AppearanceSelection& selection, const AppearanceDatabase& database )
    {
        _selection                        = selection;
        _bSelectionSet                    = SW_TRUE;
        _pPreviewDatabase                 = &database;
        const GameObjectManager* pManager = findMutableManager();
        // 베이크한 메시는 틱이 받아 건다 — 플레이하지 않는 씬에 입히면 영영 걸리지 않으므로 오류로 알린다(그 자리에서 기다리지 않는다).
        if ( pManager == nullptr || pManager->hasBegunPlay() == false )
        {
            SW_LOG_ERROR_ID( "CharacterAppearance.AppearancePreviewNeedsPlaying", "Appearance preview needs a playing scene (ScenePreviewPolicy::_bPlay) - '%#' is not dressed", getOwnerName().c_str() );
            return;
        }
        if ( _bStarted == SW_TRUE )
            requestAssemble(); // 아직 시작 전이면(방금 붙인 컴포넌트 — 다음 틱에 시작) `onBeginPlay` 가 조립한다
    }

    void CharacterAppearanceComponent::applySelection( const AppearanceSelection& selection )
    {
        _selection        = selection;
        _bSelectionSet    = SW_TRUE;
        _pPreviewDatabase = nullptr; // 게임 서비스로 조립한다 — 미리보기 데이터와 섞지 않는다
        if ( _bStarted == SW_TRUE )
            requestAssemble(); // 시작 전이면 `onBeginPlay` 가 조립한다
    }

    bool CharacterAppearanceComponent::applySliderValue( const hashed_string& parameter, float32 value )
    {
        CustomizationValue changed;
        changed._parameter = parameter;
        changed._number._x = value;
        return applyCustomization( changed, CustomizationValueType::Number );
    }

    bool CharacterAppearanceComponent::applyColorValue( const hashed_string& parameter, const float4& color )
    {
        CustomizationValue changed;
        changed._parameter = parameter;
        changed._number    = color;
        return applyCustomization( changed, CustomizationValueType::Color );
    }

    bool CharacterAppearanceComponent::applyOptionValue( const hashed_string& parameter, const hashed_string& option )
    {
        CustomizationValue changed;
        changed._parameter = parameter;
        changed._option    = option;
        return applyCustomization( changed, CustomizationValueType::Option );
    }

    bool CharacterAppearanceComponent::placeSkinLayer( const hashed_string& layer, float32 u, float32 v, float32 scale, float32 degrees )
    {
        AppearanceSelection selection;
        captureSelection( selection );
        const AppearanceDatabase* pDatabase  = findDatabase();
        const SkinLayerDef*       pDef       = pDatabase != nullptr ? pDatabase->getSkinLayers().findLayer( layer ) : nullptr;
        const bool                bBodyReady = selection._basePresetID.empty() == false;
        const bool                bPlaceable = pDef != nullptr && pDef->_bPlaceable == SW_TRUE;
        if ( bBodyReady == false || bPlaceable == false )
        {
            SW_LOG_WARNING_ID( "CharacterAppearance.SkinLayerRejected", "Appearance of '%#' cannot place skin layer '%#' (not dressed, unknown or not placeable)", getOwnerName().c_str(), layer.c_str() );
            return false;
        }
        SkinLayerValue* pValue = VectorUtil::findBy<&SkinLayerValue::_layer>( selection._listSkinLayer, layer );
        if ( pValue == nullptr )
        {
            SkinLayerValue added;
            added._layer   = layer;
            added._color   = pDef->_defaultColor;
            added._opacity = pDef->_defaultOpacity;
            selection._listSkinLayer.push_back( added );
            pValue = &selection._listSkinLayer.back();
        }
        const float32 size = MathUtil::clamp( scale, SkinLayerValue::kMinScale, SkinLayerValue::kMaxScale );
        pValue->_offset    = float2{ MathUtil::clamp( u, 0.0f, 1.0f ), MathUtil::clamp( v, 0.0f, 1.0f ) };
        pValue->_scale     = float2{ size, size };
        pValue->_rotation  = Radians::fromDegrees( MathUtil::clamp( degrees, -SkinLayerValue::kMaxRotation, SkinLayerValue::kMaxRotation ) );
        pValue->quantize(); // 공유 코드 · 세이브와 같은 격자 — 보낸 쪽과 받은 쪽의 굽기가 같다
        applySelection( selection );
        return true;
    }

    bool CharacterAppearanceComponent::removeSkinLayer( const hashed_string& layer )
    {
        AppearanceSelection selection;
        captureSelection( selection );
        const size_t countBefore = selection._listSkinLayer.size();
        VectorUtil::removeIf( selection._listSkinLayer, [&layer]( const SkinLayerValue& value )
        { return value._layer == layer; } );
        if ( selection._listSkinLayer.size() == countBefore )
            return false;
        applySelection( selection );
        return true;
    }

    bool CharacterAppearanceComponent::applyCustomization( const CustomizationValue& value, CustomizationValueType valueType )
    {
        const utf8* const   pOwnerName = getOwnerName().c_str();
        AppearanceSelection selection;
        captureSelection( selection );
        if ( selection._basePresetID.empty() )
        {
            SW_LOG_WARNING_ID( "CharacterAppearance.NotDressed", "Appearance of '%#' is not dressed yet - the value '%#' is not changed", pOwnerName, value._parameter.c_str() );
            return false;
        }
        const AppearanceDatabase*     pDatabase = findDatabase();
        const CustomizationSchemaDef* pSchema   = pDatabase != nullptr ? pDatabase->getSchemas().findSchema( selection._schema ) : nullptr;
        const CustomizationParamDef*  pParam    = pSchema != nullptr ? pSchema->findParameter( value._parameter ) : nullptr;
        // 고르기 · 부착은 값이 같은 모양(항목 이름)이다 — 항목이 스키마에 있어야 한다.
        const bool bOption  = valueType == CustomizationValueType::Option;
        const bool bType    = pParam != nullptr && CustomizationTypeInfo::find( pParam->_type )._valueType == valueType;
        const bool bApplied = bType && ( bOption == false || pParam->findOption( value._option ) != nullptr ) && pSchema->applyValue( value, true, selection._customization );
        if ( bApplied == false )
        {
            SW_LOG_WARNING_ID( "CharacterAppearance.ValueRejected", "Appearance of '%#': schema '%#' takes no such value for '%#' (unknown parameter, another type or an unknown option)", pOwnerName,
                               selection._schema.c_str(), value._parameter.c_str() );
            return false;
        }
        applySelection( selection );
        return true;
    }

    void CharacterAppearanceComponent::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        const AppearanceDatabase* pDatabase = findDatabase();
        // 게임 선택만 싣는다 — 미리보기(편집기 데이터)는 세이브의 뜻이 없다
        uint8  bSelection = _bSelectionSet == SW_TRUE && _pPreviewDatabase == nullptr && pDatabase != nullptr ? SW_TRUE : SW_FALSE;
        string code       = io.isWriting() && bSelection == SW_TRUE ? AppearanceSelection::encode( _selection, *pDatabase ) : string{};
        io.flag( bSelection );
        io.value( code );
        vector<AppearanceSlotItem> listOverride = io.isWriting() ? _listSlotOverride : vector<AppearanceSlotItem>{};
        io.list( listOverride, 8, [&io]( AppearanceSlotItem& slotOverride )
        {
            io.value( slotOverride._slot );
            io.value( slotOverride._itemID );
        } );
        // 놓은 부품은 살아 있는 것만 놓은 차례로 싣는다. 읽으면 같은 차례로 다시 세워 `recordDerivedOrder` 의 열쇠가 찍을 때와 같다.
        GameObjectManager*              pManager = findMutableManager();
        vector<ReleasedPartList::Entry> listReleased;
        if ( io.isWriting() && pManager != nullptr )
            _releasedParts.collectLive( *pManager, listReleased );
        io.list( listReleased, []( StateIO& entryIO, ReleasedPartList::Entry& released )
        {
            entryIO.value( released._partName );
            entryIO.value( released._asset );
            entryIO.value( released._material );
            entryIO.value( released._world );
            entryIO.value( released._breakStrain );
            uint8                bHasFlags = released._renderFlags.has_value() ? SW_TRUE : SW_FALSE;
            PrimitiveRenderFlags flags     = released._renderFlags.value_or( PrimitiveRenderFlags{} );
            entryIO.flag( bHasFlags );
            entryIO.flag( flags._bCastShadow );
            entryIO.flag( flags._bRenderInMainPass );
            entryIO.flag( flags._bRenderInCapture );
            entryIO.value( flags._renderLayerMask );
            entryIO.value( flags._lightingChannels );
            if ( bHasFlags == SW_TRUE )
                released._renderFlags = flags;
        } );
        // 되살린 애니메이터는 끼는 몽타주를 이어 튼다 — 돌아갈 상태를 함께 실어야 끝난 자세에 멈추지 않는다.
        hashed_string equipMontage     = _equipMontage;
        hashed_string equipResumeState = _equipResumeState;
        io.value( equipMontage );
        io.value( equipResumeState );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 읽기 — 지역 값이 끝까지 맞은 뒤에만 바꾼다
        AppearanceSelection selection;
        if ( bSelection == SW_TRUE )
        {
            if ( pDatabase == nullptr )
            {
                io.fail();
                return;
            }
            const expected<void> decoded = AppearanceSelection::decode( code, *pDatabase, selection );
            if ( decoded.has_value() == false )
            {
                SW_LOG_WARNING_ID( "CharacterAppearance.SavedSelectionUnreadable", "Saved appearance of '%#' is not a readable share code: %#", getOwnerName().c_str(),
                                   decoded.error() );
                io.fail();
                return;
            }
        }
        _listSlotOverride = std::move( listOverride );
        _selection        = std::move( selection );
        _bSelectionSet    = bSelection;
        _pPreviewDatabase = nullptr;
        _equipMontage     = equipMontage;
        _equipResumeState = equipResumeState;
        // 놓은 부품은 이 자리에서 같은 차례로 다시 세운다. 다음 프레임에 세우면 리플레이 키의 물리 상태가 그 바디를 짝짓지 못한다.
        _releasedParts.destroyAll( pManager );
        _releasedParts.restore( pManager, std::move( listReleased ), _presetID );
        if ( pManager != nullptr )
            recordDerivedOrder( *pManager );
    }

    void CharacterAppearanceComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return;
        _assembledKey.reset();     // 복원이 몸 · 부품의 값을 되돌렸을 수 있다
        cancelScheduledAssemble(); // 줄에 서 있었어도 아래가 새로 예약한다
        GameObjectManager* const pManager = findMutableManager();
        if ( _bStarted == SW_FALSE || pManager == nullptr )
            return;
        // 되돌린 부품은 복원 안에서 서야 리플레이 키의 바디와 짝지어진다 — 프레임의 시간이 없어도 줄을 서지 않는다.
        _bAssembleScheduled = SW_TRUE;
        pManager->executeOrDeferPostTickOnComponent( *this, []( CharacterAppearanceComponent& appearance, GameObjectManager& manager )
        { appearance.startScheduledAssemble( manager, false ); } );
    }

    void CharacterAppearanceComponent::captureSelection( AppearanceSelection& outSelection ) const
    {
        // 선택 길은 요청한 선택이 정본이다 — 아직 조립하지 않은 같은 프레임의 둘째 편집이 첫 편집을 잃지 않는다. 프리셋 길은 지난 조립의 펼친 프리셋이다.
        if ( _bSelectionSet == SW_FALSE )
        {
            // 조립이 줄에 서 있으면 지난 조립은 옛 프리셋이다 — 그것을 고쳐 입히면 새 프리셋을 잃는다.
            const AppearanceDatabase* pDatabase = _bAssembleScheduled == SW_TRUE ? findDatabase() : nullptr;
            ExpandedAppearance        waiting;
            const bool                bWaiting = pDatabase != nullptr && expandSpec( *pDatabase, waiting );
            if ( bWaiting )
                CharacterAppearanceComponentInternal::applySlotOverrides( _listSlotOverride, waiting._listSlot );
            AppearanceSelection::captureSelection( bWaiting ? waiting : _state.getSpec(), outSelection );
            return;
        }
        outSelection = _selection;
        CharacterAppearanceComponentInternal::applySlotOverrides( _listSlotOverride, outSelection._listSlot );
    }

    hashed_string CharacterAppearanceComponent::findVoiceSound() const
    {
        AppearanceSelection selection;
        captureSelection( selection );
        const AppearanceDatabase*     pDatabase = findDatabase();
        const CustomizationSchemaDef* pSchema   = pDatabase != nullptr ? pDatabase->getSchemas().findSchema( selection._schema ) : nullptr;
        if ( pSchema == nullptr )
            return hashed_string{};
        CustomizationValueSet values;
        if ( pSchema->normalize( selection._customization, values, nullptr ).has_value() == false )
            return hashed_string{};
        for ( const CustomizationParamDef& param : pSchema->_listParameter )
        {
            const CustomizationValue*               pValue  = values.findValue( param._name );
            const CustomizationParamDef::OptionDef* pOption = pValue != nullptr ? param.findOption( pValue->_option ) : nullptr;
            const bool                              bVoiced = pOption != nullptr && pOption->_voiceSound.empty() == false;
            if ( bVoiced && param.isActive( *pSchema, values ) )
                return pOption->_voiceSound;
        }
        return hashed_string{};
    }

    void CharacterAppearanceComponent::setSlotItem( const hashed_string& slot, const hashed_string& itemID )
    {
        const AppearanceSlotItem* pOverride = VectorUtil::findBy<&AppearanceSlotItem::_slot>( _listSlotOverride, slot );
        if ( pOverride != nullptr && pOverride->_itemID == itemID )
            return;
        VectorUtil::upsertBy<&AppearanceSlotItem::_slot>( _listSlotOverride, AppearanceSlotItem{ slot, itemID } );
        if ( _bStarted == SW_TRUE )
            requestAssemble();
    }

    bool CharacterAppearanceComponent::tryComputeSpec( ExpandedAppearance& outSpec )
    {
        (void)_restore.open( *this ); // 같은 오브젝트가 시작 전에 사양을 물어도 세이브의 선택으로 답한다
        const AppearanceDatabase* pDatabase = findDatabase();
        const bool                bChosen   = _presetID.empty() == false || _bSelectionSet == SW_TRUE;
        return pDatabase != nullptr && bChosen && expandSpec( *pDatabase, outSpec );
    }

    void CharacterAppearanceComponent::setEquipment( const Equipment* pEquipment )
    {
        _pEquipment = pEquipment;
        _state.markEquipmentChanged(); // 같은 주소에 새 장비가 올 수 있다 — 주소 비교만으로 다시 풀지 않게 두지 않는다
        if ( _bStarted == SW_TRUE )
            requestAssemble();
    }

    void CharacterAppearanceComponent::setPartsVisible( bool bVisible )
    {
        if ( _bPartsVisible == bVisible )
            return;
        _bPartsVisible = bVisible;
        requestApplyVisibility();
    }

    void CharacterAppearanceComponent::setHiddenSlots( const vector<hashed_string>& listSlot )
    {
        if ( _listHiddenSlot == listSlot )
            return;
        _listHiddenSlot = listSlot;
        requestApplyVisibility();
    }

    void CharacterAppearanceComponent::handleFirstPersonViewChanged( const bool& bFirstPerson )
    {
        const uint8 firstPersonFlag = bFirstPerson ? SW_TRUE : SW_FALSE;
        if ( _bSeenInFirstPerson == firstPersonFlag )
            return;
        _bSeenInFirstPerson = firstPersonFlag;
        requestApplyVisibility();
    }

    uint32 CharacterAppearanceComponent::countPartsHiddenFromMainView() const
    {
        GameObjectManager* pManager = findMutableManager();
        uint32             count    = 0;
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            bool bHidden = false;
            if ( pManager != nullptr )
            {
                forEachPartMesh( *pManager, spawned, [&bHidden]( const MeshComponent& mesh, const hashed_string& /*source*/ )
                { bHidden = bHidden || mesh.isHiddenFromMainView(); } );
            }
            count += bHidden ? 1u : 0u;
        }
        return count;
    }

    void CharacterAppearanceComponent::requestApplyVisibility()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        // 메시 보임은 렌더 상태이므로, 틱 안이면 틱 뒤에 적용한다.
        pManager->executeOrDeferPostTickOnComponent( *this,
                                                     []( CharacterAppearanceComponent& appearance, GameObjectManager& manager )
        { appearance.applyVisibility( manager ); } );
    }

    void CharacterAppearanceComponent::setSlotHidden( const hashed_string& slot, bool bHidden )
    {
        vector<hashed_string> listSlot = _listHiddenSlot;
        VectorUtil::removeValue( listSlot, slot );
        if ( bHidden )
            listSlot.push_back( slot );
        setHiddenSlots( listSlot );
    }

    void CharacterAppearanceComponent::despawnParts()
    {
        removeParts( false );
    }

    void CharacterAppearanceComponent::destroyOwnerStowingParts()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        // 소켓에서 떼기(계층 바꾸기)는 틱 밖의 일이다 — 지우기도 같은 때로 미뤄 순서를 지킨다.
        pManager->executeOrDeferPostTickOnComponent( *this, []( CharacterAppearanceComponent& appearance, GameObjectManager& manager )
        {
            appearance.removeParts( true );
            manager.destroyGameObject( &appearance.getOwner() );
        } );
    }

    SpawnStateReset CharacterAppearanceComponent::resetToSpawnState()
    {
        // 줄에 선 조립은 버린다 — 꺼진 풀 오브젝트를 입히지 않고, 다시 켜진 뒤에 지금 프리셋으로 입힌다.
        const bool bHasParts = _listSpawnedPart.empty() == false || _listOutgoingPart.empty() == false;
        if ( bHasParts || _bAssembleScheduled == SW_TRUE )
        {
            removeParts( true ); // 풀 반환은 틱 밖이다 — 소켓에서 떼기를 바로 한다
            _bPartsStripped = _bStarted;
            cancelScheduledAssemble();
            setCanEverTick( true ); // 다시 켜진 첫 틱이 입힌다(`_bPartsStripped`)
        }
        _releasedParts.destroyAll( findMutableManager() );
        _surface.getState().clear();
        _assembledKey.reset(); // 부품이 없어 `removeParts` 를 지나지 않아도 표면은 비웠다
        return SpawnStateReset::Reset;
    }

    void CharacterAppearanceComponent::removeParts( bool bPool )
    {
        unlinkRigUnits();
        reclaimOutgoingParts();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            for ( const SpawnedPart& part : _listSpawnedPart )
            {
                retirePart( *pManager, part, bPool );
            }
        }
        _listSpawnedPart.clear();
        // 차림이 몸에 건 것도 함께 거둔다. 다시 입으면 조립이 다시 건다.
        _equipMontage     = hashed_string{};
        _equipResumeState = hashed_string{};
        if ( SkeletalAnimatorComponent* const pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>() )
            pAnimator->setAnimationSetOverrides( vector<hashed_string>{} );
        if ( CharacterControllerComponent* const pController = getOwner().getComponent<CharacterControllerComponent>() )
            pController->setHeightOffset( CharacterHeightSource::FootLift, 0.0f );
        _assembledKey.reset(); // 같은 차림을 다시 조립해도 부품을 다시 세운다
    }

    void CharacterAppearanceComponent::retirePart( GameObjectManager& manager, const SpawnedPart& spawned, bool bPool ) const
    {
        if ( spawned._bMerged == SW_TRUE )
        {
            for ( const TComponentHandle<MeshSectionComponent>& handle : spawned._listSection )
            {
                CharacterAppearanceComponentInternal::removeSection( manager, getOwner(), handle, spawned._partName, _presetID );
            }
            return;
        }
        GameObject* const pObject = manager.resolveGameObject( spawned._object );
        if ( pObject == nullptr )
            return;
        // 프리팹에서 스폰한 소켓 부품만 풀에 넣는다 — 스킨드 · 단단한 조각 · 스프라이트는 이 컴포넌트가 만든 작은 오브젝트라 다시 세우는 비용이 작다
        // (풀 열쇠가 에셋 · 머티리얼뿐이라 구간 머티리얼을 담지 못한다). 풀이 거절하면(물리로 떨어짐) 지운다.
        using Internal       = CharacterAppearanceComponentInternal;
        const bool bPoolable = bPool && spawned._bPooled == SW_TRUE;
        if ( bPoolable )
        {
            // 염색은 이 외형이 만든 런타임 인스턴스다(`applyParameter`) — 버려서 프리팹 그대로 쉬게 한다. 꺼낸 쪽의 외형이 자기 값을 다시 입힌다.
            Internal::forEachMesh( *pObject, []( MeshComponent& mesh )
            { mesh.setMaterialInstance( nullptr ); } );
            if ( manager.getSubsystem<SocketPartPoolSubsystem>().storePart( *pObject, Internal::makePoolKey( spawned._asset, spawned._material, spawned._renderFlags ) ) )
                return;
        }
        manager.destroyGameObject( pObject );
    }

    void CharacterAppearanceComponent::retireOutgoingParts( GameObjectManager& manager )
    {
        for ( const SpawnedPart& outgoing : _listOutgoingPart )
        {
            retirePart( manager, outgoing, false );
        }
        _listOutgoingPart.clear();
    }

    void CharacterAppearanceComponent::reclaimOutgoingParts()
    {
        for ( SpawnedPart& outgoing : _listOutgoingPart )
        {
            _listSpawnedPart.push_back( std::move( outgoing ) );
        }
        _listOutgoingPart.clear();
    }

    template <typename Func>
    void CharacterAppearanceComponent::forEachPartMesh( GameObjectManager& manager, const SpawnedPart& spawned, Func&& func ) const
    {
        if ( spawned._bMerged == SW_TRUE )
        {
            // 합친 조각 i 는 부품의 i 번째 `<Section>` 이다(`makeMergePart` 순서). 합친 구간 이름은 조립이 만든 것이라 원본 구간 이름을 따로 넘긴다.
            const vector<ResolvedPart>& listPart = _state.getResolved()._listPart;
            const ResolvedPart* const   pPart    = spawned._partIndex < listPart.size() ? &listPart[spawned._partIndex] : nullptr; // 물러나는 부품은 해석에 없다
            for ( size_t index = 0; index < spawned._listSection.size(); ++index )
            {
                MeshSectionComponent* pSection = manager.resolveComponent( spawned._listSection[index] );
                const hashed_string   source   = pPart != nullptr && index < pPart->_listSection.size() ? pPart->_listSection[index]._name : hashed_string{};
                if ( pSection != nullptr )
                    func( *pSection, source ); // 아직 합친 메시를 걸기 전이면 구간 컴포넌트가 없다
            }
            return;
        }
        GameObject* pObject = manager.resolveGameObject( spawned._object );
        if ( pObject != nullptr )
        {
            CharacterAppearanceComponentInternal::forEachMesh( *pObject, [&func]( MeshComponent& mesh )
            { func( mesh, mesh.getSectionName() ); } ); // 합치지 않은 부품은 주 메시 · 구간 컴포넌트가 원본 구간 이름을 그대로 가진다(`applyPartSections`)
        }
    }

    template <typename Func>
    void CharacterAppearanceComponent::forEachSurfaceMesh( GameObjectManager& manager, Func&& func )
    {
        for ( uint32 partIndex = 0; partIndex < _surface.getState().getPartCount() && partIndex < _state.getResolved()._listPart.size(); ++partIndex )
        {
            if ( static_cast<int32>( partIndex ) == _bodyPart )
            {
                SkeletalMeshComponent* pBody = getOwner().getComponent<SkeletalMeshComponent>();
                if ( pBody != nullptr )
                    func( *pBody, partIndex );
                for ( const TComponentHandle<MeshSectionComponent>& handle : _listBodySection )
                {
                    MeshSectionComponent* pSection = manager.resolveComponent( handle );
                    if ( pSection != nullptr )
                        func( *pSection, partIndex );
                }
                continue;
            }
            for ( const SpawnedPart& spawned : _listSpawnedPart )
            {
                if ( spawned._partIndex == partIndex && spawned._bSocketPart == SW_FALSE )
                {
                    forEachPartMesh( manager, spawned, [&func, partIndex]( MeshComponent& mesh, const hashed_string& /*source*/ )
                    { func( mesh, partIndex ); } );
                }
            }
        }
    }

    bool CharacterAppearanceComponent::isSkinMaterial( const Material& material )
    {
        return material.isKeywordEnabled( "MATERIAL_LOBE_SUBSURFACE" ) && material.isKeywordEnabled( "MATERIAL_EYE" ) == false &&
               material.isKeywordEnabled( "MATERIAL_NET_UNDERLAYER" ) == false;
    }

    optional<CharacterAppearanceComponent::SurfaceSpot> CharacterAppearanceComponent::traceSurface( const float3& origin, const float3& direction, float32 maxDistance, bool bClothing )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || _surface.isActive() == false )
            return {};
        optional<SurfaceSpot>   found;
        vector<BodySurfacePick> listSurface( 1 ); // 같은 메시의 구간은 스키닝 결과를 다시 쓴다(`refresh`)
        forEachSurfaceMesh( *pManager, [&]( MeshComponent& mesh, uint32 partIndex )
        {
            // 옷 부품에 딸린 드러난 살 구간(팔 · 손)은 부품 번호가 아니라 머티리얼이 가른다
            const Material* pMaterial    = mesh.getMaterial();
            const bool      bSkinSurface = static_cast<int32>( partIndex ) == _bodyPart || ( pMaterial != nullptr && isSkinMaterial( *pMaterial ) );
            // 옷은 찢김을 그릴 수 있는 머티리얼이다. 머리카락 · 눈썹(hair.hlsl)에 찍으면 아무것도 안 보이고 살에 갈 판정만 가로챈다.
            const bool            bClothingPart = bSkinSurface == false && pMaterial != nullptr && pMaterial->findProperty( hashed_string( "_surfaceTear" ) ) != nullptr;
            const bool            bWanted       = bClothing ? bClothingPart : bSkinSurface;
            const Mesh*           pMesh         = mesh.getRawMesh();
            const GameObject&     object        = mesh.getOwner();
            const SceneComponent* pScene        = object.getPrimarySceneComponent();
            // 스킨 메시는 CPU 정점을 쥔다. 놓은 단단한 메시는 맞았다고 디스크를 다시 읽지 않는다
            const bool bSkip = bWanted == false || pMesh == nullptr || pScene == nullptr || pMesh->getCPUAccess() != MeshCPUAccess::Keep;
            if ( bSkip )
                return;
            const SkeletalMeshComponent* pUnit = object.getComponent<SkeletalMeshComponent>();
            vector<float4x4>             listPalette{}; // 유닛이 없으면 비어 있어 스키닝하지 않는다
            const vector<float32>        listNoWeight{};
            BodySurfacePick&             surface = listSurface.front();
            if ( pUnit != nullptr )
                pUnit->computeSkinPalette( listPalette );
            surface.refresh( *pMesh, pUnit != nullptr ? pUnit->getMorphWeights() : listNoWeight, listPalette, pScene->getWorldMatrix() );
            surface._listIndex              = pMesh->getIndices();
            const hashed_string sectionName = mesh.getSectionName();
            for ( const MeshSection& section : pMesh->getSections() )
            {
                if ( section._name == sectionName )
                    surface._listIndex = vector_reference<const uint32>{ pMesh->getIndices().data() + section._firstIndex, section._indexCount };
            }
            BodySurfaceHit hit{};
            if ( BodySurfaceHit::pick( listSurface, origin, direction, hit ) == false || hit._distance > maxDistance )
                return;
            const bool bFarther = found.has_value() && hit._distance >= found->_distance;
            if ( bFarther == false )
                found = SurfaceSpot{ hit._uv, hit._distance, partIndex };
        } );
        return found;
    }

    bool CharacterAppearanceComponent::isMergedPart( const ResolvedPart& part, int32 partIndex ) const
    {
        const bool bBodyPartKnown = _bodyPart >= 0 && static_cast<size_t>( _bodyPart ) < _state.getResolved()._listPart.size();
        const bool bOwnsRig       = part._rig.empty() == false;
        const bool bFollowsBody   = part.isSkinnedFollower() && bOwnsRig == false && partIndex != _bodyPart;
        const bool bMergeable     = _bMergeParts == SW_TRUE && bBodyPartKnown;
        if ( bMergeable == false || bFollowsBody == false )
            return false;
        // 몸과 같은 스켈레톤(적지 않으면 몸의 것)만 한 유닛이 스키닝한다.
        const ResolvedPart& body = _state.getResolved()._listPart[static_cast<size_t>( _bodyPart )];
        return part._skeleton.empty() || part._skeleton == body._skeleton;
    }

    bool CharacterAppearanceComponent::hasMergedParts() const
    {
        return ContainerUtil::containsIf( _listSpawnedPart, []( const SpawnedPart& spawned )
        { return spawned._bMerged == SW_TRUE; } );
    }

    bool CharacterAppearanceComponent::isAwaitingMergedMesh() const
    {
        return isMergedMeshAwaited( hasMergedParts(), _meshAssembly.isMergedApplied(), _meshAssembly.isAwaiting() );
    }

    bool CharacterAppearanceComponent::isAwaitingFirstOutfit() const
    {
        return _bAssembleScheduled == SW_TRUE && _bJobQueued == SW_TRUE && _assembledKey.has_value() == false;
    }

    bool CharacterAppearanceComponent::isAwaitingFit( const SpawnedPart& spawned ) const
    {
        if ( spawned._bSocketPart == SW_TRUE || spawned._bWorn == SW_TRUE )
            return false;
        // 물러나는 부품이 있으면 피팅하지 않는 새 부품도 기다린다. 먼저 나타나면 옛 옷과 겹쳐 그린다.
        const bool bWaitsForMesh = _listOutgoingPart.empty() == false || _state.getResolved()._listPart[spawned._partIndex]._fit.empty() == false;
        return isFitAwaited( bWaitsForMesh, false, _meshAssembly.isAwaiting() );
    }

    bool CharacterAppearanceComponent::tryGetSocketWorldTransform( const hashed_string& fullName, float4x4& outWorldTransform ) const
    {
        const GameObjectManager* pManager = findManager(); // 읽기다 — 틱(애니메이션 알림)에서 부른다
        if ( pManager == nullptr || _assembleCount == 0 )
            return false;
        float4x4 socketInUnit;
        uint32   unitIndex = AppearanceSocketRig::kNoUnit;
        if ( _rig.tryGetSocketUnitTransform( fullName, _socketPose.getBones(), socketInUnit, unitIndex ) == false )
            return false;
        // 소켓이 속한 유닛 하나의 월드만 읽는다(몸은 이 오브젝트, 부품은 그 부품 오브젝트, 지난 프레임에 적용된 위치).
        const GameObject*     pObject = pManager->resolveGameObject( findUnitHandle( unitIndex ) );
        const SceneComponent* pScene  = pObject != nullptr ? CharacterAppearanceComponentInternal::findUnitScene( *pObject ) : nullptr;
        if ( pScene == nullptr )
            return false;
        outWorldTransform = socketInUnit * pScene->getWorldMatrix();
        return true;
    }

    bool CharacterAppearanceComponent::tryGetBindSocketTransform( const hashed_string& fullName, float4x4& outUnitTransform ) const
    {
        // 바인드 포즈는 몸에만 있다. 부품 유닛의 소켓은 몸 공간 값이 아니므로 찾지 못한 것으로 둔다.
        float4x4 socketInUnit;
        uint32   unitIndex = AppearanceSocketRig::kNoUnit;
        if ( _rig.tryGetSocketUnitTransform( fullName, _socketPose.getBindBones(), socketInUnit, unitIndex ) == false || unitIndex != AppearanceSocketRig::kBodyUnit )
            return false;
        outUnitTransform = socketInUnit;
        return true;
    }

    void CharacterAppearanceComponent::collectPartObjects( vector<GameObjectHandle>& outListObject ) const
    {
        outListObject.clear();
        for ( const SpawnedPart& part : _listSpawnedPart )
        {
            if ( part._bMerged == SW_FALSE ) // 합친 부품은 오브젝트가 없다(몸 오브젝트의 구간으로 그린다)
                outListObject.push_back( part._object );
        }
    }

    void CharacterAppearanceComponent::recordDerivedOrder( GameObjectManager& manager ) const
    {
        // 해석의 부품 차례를 열쇠로 준다. `_listSpawnedPart` 는 다시 조립할 때 남긴 부품이 앞에 서서 세운 차례가 조립 이력마다 다르고, 복원은 한 번에 조립한다.
        // 부품 풀에서 꺼낸 부품(장비를 바꿔 다시 조립했다)도 여기서 이 외형의 것으로 다시 적힌다.
        for ( const SpawnedPart& part : _listSpawnedPart )
        {
            GameObject* const pObject = part._bMerged == SW_FALSE ? manager.resolveGameObject( part._object ) : nullptr; // 합친 부품은 오브젝트가 없다
            if ( pObject != nullptr )
                recordSpawnedChild( *pObject, SpawnedChildKey::make( 0, static_cast<uint32>( part._partIndex ) ) );
        }
        // 놓은 부품은 해석 부품 뒤(종류 1)에 놓은 차례로 둔다. 해석에서 빠졌어도 (주인, 차례)가 이어진다.
        for ( size_t index = 0; index < _releasedParts.getList().size(); ++index )
        {
            GameObject* const pObject = manager.resolveGameObject( _releasedParts.getList()[index]._object );
            if ( pObject != nullptr )
                recordSpawnedChild( *pObject, SpawnedChildKey::make( 1, static_cast<uint32>( index ) ) );
        }
        // 물러나는 부품(종류 2)은 옛 해석의 차례를 들고 있으면 새 부품의 열쇠와 겹친다. 복원은 이것을 세우지 않는다.
        for ( size_t index = 0; index < _listOutgoingPart.size(); ++index )
        {
            GameObject* const pObject = manager.resolveGameObject( _listOutgoingPart[index]._object );
            if ( pObject != nullptr )
                recordSpawnedChild( *pObject, SpawnedChildKey::make( 2, static_cast<uint32>( index ) ) );
        }
    }

    GameObjectHandle CharacterAppearanceComponent::findPartObject( const hashed_string& partName ) const
    {
        for ( const SpawnedPart& part : _listSpawnedPart )
        {
            if ( part._partName == partName && part._bMerged == SW_FALSE )
                return part._object;
        }
        return GameObjectHandle{};
    }

    void CharacterAppearanceComponent::restartPartDynamics( GameObjectManager& manager, const SpawnedPart& spawned ) const
    {
        GameObject*            pObject = spawned._bMerged == SW_FALSE ? manager.resolveGameObject( spawned._object ) : nullptr;
        PoseModifierComponent* pRig    = pObject != nullptr ? pObject->getComponent<PoseModifierComponent>() : nullptr;
        if ( pRig != nullptr )
            pRig->resetRig();
    }

    GameObjectHandle CharacterAppearanceComponent::findSlotPartObject( const hashed_string& slot ) const
    {
        for ( const SpawnedPart& part : _listSpawnedPart )
        {
            const bool bLooseSocketPart = part._bSocketPart == SW_TRUE && part._bMerged == SW_FALSE;
            if ( part._owner == slot && bLooseSocketPart )
                return part._object;
        }
        return GameObjectHandle{};
    }

    // ------------------------------------------------------------------------------
    // 조립(게임 스레드, 틱 밖)
    // ------------------------------------------------------------------------------
    void CharacterAppearanceComponent::setRuntimeBodyChannel( const hashed_string& channel, float32 value, TickContext* pContext )
    {
        const bool bChanged = _bodyShape.setRuntimeValue( channel, value );
        if ( bChanged == false || _bStarted == SW_FALSE )
            return;
        if ( pContext != nullptr )
            requestAssemble( *pContext );
        else
            requestAssemble();
    }

    optional<float32> CharacterAppearanceComponent::findRuntimeBodyChannel( string_view channel ) const
    {
        return _bodyShape.findRuntimeValue( hashed_string( string( channel ) ) );
    }

    void CharacterAppearanceComponent::requestAssemble()
    {
        restartAssembleSplit();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || _bAssembleScheduled == SW_TRUE )
            return;
        // 조립은 사건(시작 · 선택 · 장비 · 데이터 다시 읽기)마다 한 번이고 깃발로 합친다 — 매 프레임 일(표면 감쇠)은 자기 상태라 틱에 남는다.
        _bAssembleScheduled = SW_TRUE;
        pManager->executeOrDeferPostTickOnComponent( *this, []( CharacterAppearanceComponent& appearance, GameObjectManager& manager )
        { appearance.startScheduledAssemble( manager, true ); } );
    }

    void CharacterAppearanceComponent::requestAssemble( TickContext& context )
    {
        restartAssembleSplit();
        if ( _bAssembleScheduled == SW_TRUE )
            return;
        _bAssembleScheduled = SW_TRUE;
        context.deferPostTickOnComponent( *this, []( CharacterAppearanceComponent& appearance, GameObjectManager& manager )
        { appearance.startScheduledAssemble( manager, true ); } );
    }

    void CharacterAppearanceComponent::cancelScheduledAssemble()
    {
        _bAssembleScheduled = SW_FALSE;
        _assembleSplit      = AppearanceAssembleSplit::None;
    }

    void CharacterAppearanceComponent::restartAssembleSplit()
    {
        if ( _assembleSplit != AppearanceAssembleSplit::None )
            _assembleSplit = AppearanceAssembleSplit::Interrupted;
    }

    void CharacterAppearanceComponent::startScheduledAssemble( GameObjectManager& manager, bool bCanWait )
    {
        if ( _bAssembleScheduled == SW_FALSE )
            return; // 걸어 둔 사이에 이미 조립했거나 끝났다
        AppearanceJobSystem* pJobs = manager.findFrameSystem<AppearanceJobSystem>();
        if ( pJobs == nullptr )
        {
            runScheduledAssemble( false );
            return;
        }
        pJobs->assembleOrEnqueue( *this, bCanWait );
        // 처음 입거나 부품을 걷은 것이 줄에 섰으면 맨몸이 보이지 않게 몸을 숨긴다 — 소켓 작업의 준비 질의(`isOutfitReady`)가 입은 뒤 푼다.
        SkeletalMeshComponent* const pBody = isAwaitingFirstOutfit() ? getOwner().getComponent<SkeletalMeshComponent>() : nullptr;
        if ( pBody != nullptr )
        {
            registerSocketTask( *pBody );
            pBody->markAnimationAssetsPending();
        }
    }

    bool CharacterAppearanceComponent::isAssembleHeldByMesh() const
    {
        // 온전히 입은 캐릭터만 기다린다. 아직 한 번도 그리지 않은 몸(첫 병합)은 곧 바뀔 차림을 보이지 않게 앞의 것을 버리고 새로 입는다.
        return _bAssembleScheduled == SW_TRUE && _assembledKey.has_value() && _meshAssembly.isAwaiting() && isAwaitingMergedMesh() == false;
    }

    bool CharacterAppearanceComponent::runQueuedJob( GameObjectManager& manager, bool bLimited )
    {
        // 새 조립은 짓던 메시를 버린다. 줄이 밀린 동안 새 조립을 늘 먼저 하면, 갈아입기가 줄 한 바퀴보다 잦은 캐릭터는 메시를 영영 걸지 못한다.
        // 그래서 시작한 것을 걸고 나서 그때의 마지막 선택으로 한 번 조립한다(그 사이 요청은 예약 하나로 합쳐진다).
        const bool bHeld    = bLimited && isAssembleHeldByMesh();
        const bool bStepped = bHeld && runMeshAssemblyStep( manager, bLimited );
        if ( bHeld && isAssembleHeldByMesh() )
            return bStepped;
        const bool bAssembled = _bAssembleScheduled == SW_TRUE;
        if ( bAssembled )
            runScheduledAssemble( bLimited );
        if ( hasAssembleStepLeft() )
            return true; // 걸음이 남았다. 아직 요청하지 않은 메시의 걸음은 없다
        // 차림이 바뀐 조립은 앞의 메시 짓기를 버렸고, 같은 차림이면 짓던 것이 그대로 남아 있다.
        return runMeshAssemblyStep( manager, bLimited ) || bAssembled || bStepped;
    }

    void CharacterAppearanceComponent::runScheduledAssemble( bool bLimited )
    {
        _bAssembleScheduled = SW_FALSE;
        assemble( bLimited );
    }

    void CharacterAppearanceComponent::assemble( bool bLimited )
    {
        SW_PROFILE_SCOPE( "GT.Appearance.assemble" );
        setCanEverTick( true ); // 표면 · 피부 층 · 걸기 대기를 틱이 본다. 할 일이 없으면 다음 틱이 다시 끈다
        // 일찍 돌아가도(몸 · 데이터 없음) 이 판은 한 번 시도했다 — 적지 않으면 낡은 소켓 때문에 리로드 대조가 매 프레임 다시 조립한다.
        const uint32 epoch              = SharedAssetCacheLookup::getReloadEpoch();
        const bool   bBodyReady         = _assembleSplit == AppearanceAssembleSplit::BodyAssembled && _checkedReloadEpoch == epoch;
        const bool   bCanSplit          = bLimited && _assembleSplit != AppearanceAssembleSplit::Interrupted;
        _checkedReloadEpoch             = epoch;
        _bPartsStripped                 = SW_FALSE;
        _assembleSplit                  = AppearanceAssembleSplit::None;
        GameObjectManager*     pManager = findMutableManager();
        SkeletalMeshComponent* pBody    = getOwner().getComponent<SkeletalMeshComponent>();
        // 미리보기 입히기는 창이 준 데이터만, 아니면 게임 서비스만 본다(`previewSelection`) — 한쪽이 없다고 다른 쪽으로 물러서지 않는다.
        const AppearanceDatabase* pDatabase = findDatabase();
        if ( pManager == nullptr || pBody == nullptr )
        {
            SW_LOG_WARNING_ID( "CharacterAppearance.NoSkeletalMeshWear", "'%#' has no skeletal mesh to wear appearance '%#'", getOwnerName().c_str(), _presetID.c_str() );
            return;
        }
        if ( pDatabase == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceCannotAssembledNo", "Appearance '%#' cannot be assembled - no AppearanceDatabase game service", _presetID.c_str() );
            return;
        }

        vector<AppearanceDetachEvent> listDetachEvent;
        const bool                    bResumes = bBodyReady && _taskUnit == TComponentHandle<SkeletalMeshComponent>{ pBody };
        if ( bResumes == false )
        {
            if ( assembleBody( *pManager, *pBody, *pDatabase, bCanSplit, listDetachEvent ) == false )
                return;
            // 해석이 장비를 벗겨 조립을 다시 부른 것(`_bAssembleScheduled`)은 나누지 않는다. 그 요청이 새 해석을 다시 확인한다.
            const bool bFirstOutfit = _assembledKey.has_value() == false && _listSpawnedPart.empty();
            const bool bSplits      = bCanSplit && bFirstOutfit && _bAssembleScheduled == SW_FALSE;
            if ( bSplits )
            {
                registerSocketTask( *pBody ); // 입을 때까지 몸을 숨기는 준비 질의
                _assembleSplit      = AppearanceAssembleSplit::BodyAssembled;
                _bAssembleScheduled = SW_TRUE;
                return;
            }
        }
        assembleParts( *pManager, *pBody, listDetachEvent );
    }

    bool CharacterAppearanceComponent::assembleBody( GameObjectManager& manager, SkeletalMeshComponent& body, const AppearanceDatabase& database, bool bCanSplit,
                                                     vector<AppearanceDetachEvent>& outListDetachEvent )
    {
        {
            SW_PROFILE_SCOPE( "GT.Appearance.assemble.resolve" );
            ExpandedAppearance spec;
            if ( expandSpec( database, spec ) == false )
                return false;
            // 장비의 캐릭터 조건이 새 몸을 먼저 본다 — 깨진 장비를 벗긴 뒤의 차림을 조립한다.
            CharacterEquipmentComponent* pWorn = getOwner().getComponent<CharacterEquipmentComponent>();
            if ( pWorn != nullptr )
                pWorn->setCharacterSpec( spec );
            CharacterAppearanceComponentInternal::applySlotOverrides( _listSlotOverride, spec._listSlot );
            // 해석은 외형 상태 하나가 한다 — 장비 덮어쓰기와 떨어져 나감 판정이 같은 길을 지난다. 데이터 서비스가 바뀌었으면(다시 띄움) 처음부터 다시 잡는다.
            const bool bKeepsResolved = _state.usesDatabase( database );
            if ( bKeepsResolved == false )
                _state.initialize( database, spec );
            else
                _state.setSpec( spec );
            // 새 소켓 부품은 바꾸기 전에 하나씩 세워 쉬게 한다. 그동안 지난 해석 · 부품은 그대로라 지난 차림이 보인다.
            // 데이터가 바뀌어 지난 해석을 비웠으면 남은 부품이 가리킬 해석이 없고, 해석이 조립을 다시 불렀으면 그 요청이 새로 푼다 — 둘 다 준비하지 않고 바로 바꾼다.
            const bool bLookIntact = bKeepsResolved || _listSpawnedPart.empty();
            const bool bPrepares   = bCanSplit && bLookIntact && _bAssembleScheduled == SW_FALSE;
            if ( bPrepares )
            {
                (void)_state.prepare( database, _pEquipment );
                if ( prepareSocketPart( manager ) )
                {
                    _assembleSplit      = AppearanceAssembleSplit::Preparing;
                    _bAssembleScheduled = SW_TRUE;
                    return false;
                }
            }
            (void)_state.update( database, _pEquipment ); // 바뀐 것이 없으면 지난 해석을 그대로 쓴다
            _state.takeDetachEvents( outListDetachEvent );
        }

        // 같은 차림이면 여기서 끝낸다 — 부품 대조 · 소켓 표 · 머티리얼 · 표면 올리기 · 메시 조립을 다시 하지 않는다. 짓는 중인 메시 조립은 같은 입력의 것이라 그대로 둔다.
        const bool bSameKey        = _assembledKey.has_value() && *_assembledKey == computeAssemblyKey( body );
        const bool bNothingFellOff = bSameKey && outListDetachEvent.empty();
        if ( bNothingFellOff && isAssemblyIntact( manager, body ) )
            return false;

        {
            SW_PROFILE_SCOPE( "GT.Appearance.assemble.body" );
            _bodyPart = applyBodyPart( manager, body );
            applyBodyShapes( body );
        }
        {
            SW_PROFILE_SCOPE( "GT.Appearance.assemble.sockets" );
            _socketPose.rebind( body );
            ValidationContext socketIssues;
            // 캐시는 쥔 소켓을 다시 읽지 않는다. 비우는 자리가 조립 하나라야 대조를 거치지 않은 조립(풀에서 꺼냄)도 새 파일을 읽는다.
            if ( _socketCache.isStale() )
                _socketCache.clear();
            if ( _rig.rebuild( _state.getResolved(), _socketPose.getBindBones(), _socketCache, socketIssues ) == false )
                SW_LOG_ERROR_ID( "CharacterAppearance.AppearanceSockets", "Appearance '%#' sockets: %#", _presetID.c_str(), socketIssues.joinMessages().c_str() );
        }
        // 장비 소켓은 차림을 풀어야 안다(임포트 때 알 수 없다) — 소켓 표를 다시 지을 때마다 몸 소켓의 부모 본을 몸 유닛 본 LOD 의 핵심 본으로 다시 낸다.
        const ResolvedSocketTable& socketTable = _rig.getTable();
        vector<hashed_string>      listSocketBone;
        for ( uint32 socketIndex = 0; socketIndex < socketTable.getSocketCount(); ++socketIndex )
        {
            const SocketID   socketID{ socketIndex };
            const SocketDef* pDef        = socketTable.isSocketActive( socketID ) ? socketTable.findSocketDef( socketID ) : nullptr;
            const bool       bBodySocket = pDef != nullptr && socketTable.getSocketUnit( socketID ) == AppearanceSocketRig::kBodyUnit && pDef->_parent.empty() == false;
            if ( bBodySocket )
                listSocketBone.push_back( pDef->_parent );
        }
        _socketBoneRequirement = body.requireBones( std::move( listSocketBone ) );
        return true;
    }

    bool CharacterAppearanceComponent::prepareSocketPart( GameObjectManager& manager ) const
    {
        using Internal = CharacterAppearanceComponentInternal;
        SW_PROFILE_SCOPE( "GT.Appearance.prepareSocketPart" );
        SocketPartPoolSubsystem& pool = manager.getSubsystem<SocketPartPoolSubsystem>();
        vector<hashed_string>    listNeededKey; // 양손에 같은 단검이면 같은 열쇠가 둘이다
        for ( const ResolvedPart& part : _state.getNextResolved()._listPart )
        {
            if ( part._type != AppearancePartType::SocketPrefab || part._asset.empty() )
                continue;
            const bool bWorn = ContainerUtil::containsIf( _listSpawnedPart, [&manager, &part]( const SpawnedPart& spawned )
            { return spawned.matches( part ) && manager.resolveGameObject( spawned._object ) != nullptr; } );
            if ( bWorn )
                continue;
            const hashed_string poolKey = Internal::makePoolKey( part._asset, part._material, part._renderFlags );
            listNeededKey.push_back( poolKey );
            const int32 neededCount = ContainerUtil::countIf( listNeededKey, [&poolKey]( const hashed_string& key )
            { return key == poolKey; } );
            if ( pool.countResting( poolKey ) >= static_cast<uint32>( neededCount ) )
                continue;
            GameObject* const pObject = Internal::spawnSocketPrefab( manager, part._asset, part._material, part._partName );
            if ( pObject != nullptr && pool.storePart( *pObject, poolKey ) )
                return true;
            manager.destroyGameObject( pObject ); // 풀이 받지 않으면 바꿀 때 세운다
            return false;
        }
        return false;
    }

    void CharacterAppearanceComponent::assembleParts( GameObjectManager& manager, SkeletalMeshComponent& body, const vector<AppearanceDetachEvent>& listDetachEvent )
    {
        const bool bAllSpawned = syncParts( manager, body, _bodyPart, listDetachEvent );
        // 남긴 부품의 리그가 붙은 몸이 바뀌었으면(메시 · 본 비율) 그 시뮬레이션을 새 몸의 포즈에서 다시 시작한다(`restartPartDynamics`). 새 부품은 원래 처음부터다.
        const bool bBodyMoved = string_view( body.getMeshID() ) != string_view( _dynamicsBodyMesh ) ||
                                _bodyShape.getProportion().getEntries() != _listDynamicsProportion;
        if ( bBodyMoved )
        {
            for ( const SpawnedPart& spawned : _listSpawnedPart )
            {
                restartPartDynamics( manager, spawned );
            }
            _dynamicsBodyMesh       = string( body.getMeshID() );
            _listDynamicsProportion = _bodyShape.getProportion().getEntries();
        }
        attachSocketParts( manager );
        linkRigUnits( manager );
        {
            SW_PROFILE_SCOPE( "GT.Appearance.assemble.materials" );
            applyMaterialValues( manager, body );
            rebuildSurface( _surface.getFitRegionCount() ); // 영역 수는 피팅 표를 읽은 뒤 `applyMeshAssembly` 가 맞춘다
            applySurface( manager, true );
        }
        registerSocketTask( body );
        ++_assembleCount;
        requestMeshAssembly( manager );
        applyVisibility( manager ); // 메시를 기다리는 부품(`isAwaitingFit`)은 요청 뒤에야 정해진다
        applyEquipmentMotions();
        severDetachedRegions( listDetachEvent );
        // 조립이 몸에 건 값까지 담아야 다음 요청과 맞는다. 스폰하지 못한 부품이 있으면 남기지 않는다 — 다음 조립이 다시 스폰한다.
        if ( bAllSpawned )
            _assembledKey = computeAssemblyKey( body );
        else
            _assembledKey.reset();
    }

    uint64 CharacterAppearanceComponent::computeAssemblyKey( const SkeletalMeshComponent& body ) const
    {
        const PoseModifierComponent* pModifier = getOwner().getComponent<PoseModifierComponent>();
        Hasher                       hasher;
        // 선택 · 시드 · 장비 · 손상 · 염색 · 체형 축 · 부품 · 소켓 덮어쓰기
        hasher.add( _state.getResolved()._hash );
        // 다시 읽은 소켓 · 체형 · 피팅 · 메시 · 표면 채널 — 조립은 이것들의 사본을 든다
        hasher.add( SharedAssetCacheLookup::getReloadEpoch() );
        hasher.add( _pPreviewDatabase != nullptr ).add( _bMergeParts == SW_TRUE );
        for ( const BodyShapeValue& value : _bodyShape.getRuntimeValues() )
        {
            hasher.add( value._axis ).add( value._value );
        }
        // 보임
        hasher.add( _bPartsVisible == SW_TRUE ).add( _bSeenInFirstPerson == SW_TRUE );
        for ( const vector<hashed_string>* pListSlot : { &_listHiddenSlot, &_listFirstPersonHiddenSlot, &_listViewModelSlot } )
        {
            hasher.add( static_cast<uint32>( pListSlot->size() ) );
            for ( const hashed_string& slot : *pListSlot )
            {
                hasher.add( slot );
            }
        }
        hasher.add( _surfaceChannelsPath.path(), TextCase::IgnoreCase );
        // 몸에 걸린 값(다른 코드가 바꿨으면 다시 입힌다)과 리그를 이을 곳
        hasher.add( body.getMeshID(), TextCase::IgnoreCase ).add( body.getSkeletonPath(), TextCase::IgnoreCase ).add( body.getMaterialPath() );
        hasher.add( pModifier != nullptr ? pModifier->getHandle().getComponentID() : uint64{ 0 } );
        return hasher.finish();
    }

    bool CharacterAppearanceComponent::isAssemblyIntact( const GameObjectManager& manager, const SkeletalMeshComponent& body ) const
    {
        using Internal = CharacterAppearanceComponentInternal;
        if ( _taskUnit != TComponentHandle<SkeletalMeshComponent>{ &body } )
            return false; // 몸 유닛이 바뀌었거나 작업을 놓았다
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            if ( spawned._bMerged == SW_TRUE )
                continue;
            const GameObject* pObject = manager.resolveGameObject( spawned._object );
            if ( pObject == nullptr )
                return false;
            if ( spawned._bSocketPart == SW_FALSE || spawned._holderUnit == AppearanceSocketRig::kNoUnit )
                continue;
            // 게임이 떼어 낸(무장 해제) 부품은 같은 차림을 다시 입히면 다시 붙는다.
            const SocketAttachmentComponent* pBinding   = pObject->getComponent<SocketAttachmentComponent>();
            const hashed_string              socketName = Internal::getBindSocketName( _state.getResolved()._listPart[spawned._partIndex] );
            if ( pBinding == nullptr || Internal::isBoundTo( *pBinding, findUnitHandle( spawned._holderUnit ), socketName ) == false )
                return false;
        }
        return true;
    }

    bool CharacterAppearanceComponent::expandSpec( const AppearanceDatabase& database, ExpandedAppearance& outSpec ) const
    {
        const bool          bSelection = _bSelectionSet == SW_TRUE;
        const hashed_string presetID   = bSelection ? _selection._basePresetID : _presetID.key();
        const uint32        seed       = bSelection ? _selection._seed : static_cast<uint32>( _seed );
        ExpandedAppearance  base;
        if ( database.getPresets().expand( presetID, seed, database.getSlotCatalog(), database.getSets(), database.getSchemas(), base ) == false )
        {
            SW_LOG_ERROR_ID( "CharacterAppearance.AppearancePresetCouldNot", "Appearance preset '%#' could not be expanded", presetID.c_str() );
            return false;
        }
        if ( bSelection == false )
        {
            outSpec = std::move( base );
            return true;
        }
        AppearanceSelectionReport report;
        AppearanceSelection::applySelection( database, _selection, base, outSpec, report );
        if ( report.isClean() == false )
        {
            SW_LOG_WARNING_ID( "CharacterAppearance.SelectedAppearanceBaseDropped", "Selected appearance on base '%#' dropped %# values, clamped %# and reset %# slots to their defaults", presetID.c_str(),
                               static_cast<uint32>( report._listDroppedParameter.size() ), static_cast<uint32>( report._listClampedParameter.size() ), static_cast<uint32>( report._listSlotFallback.size() ) );
        }
        return true;
    }

    int32 CharacterAppearanceComponent::applyBodyPart( GameObjectManager& manager, SkeletalMeshComponent& body )
    {
        for ( size_t partIndex = 0; partIndex < _state.getResolved()._listPart.size(); ++partIndex )
        {
            const ResolvedPart& part = _state.getResolved()._listPart[partIndex];
            if ( part._owner.empty() == false || part.isSkinnedFollower() == false )
                continue; // 몸은 휘는 스킨드다(`AppearanceSocketRig` 의 몸 부품과 같은 판정)
            // 스켈레톤을 먼저 적용한다. 메시의 스킨 사본이 그 본 수를 참조하기 때문이다.
            // 적지 않은 스켈레톤은 빈 경로(암묵 스켈레톤)다 — 빈 이름의 `view()` 는 빈 글이다.
            const string_view skeletonPath = part._skeleton.view();
            if ( string_view( body.getSkeletonPath() ) != skeletonPath )
                body.setSkeletonPath( skeletonPath );
            if ( part._material.empty() == false && body.getMaterialPath() != part._material )
                body.setMaterialPath( part._material.view() );
            // 몸은 프리팹이 놓은 유닛이라 다음 차림이 저작한 깃발로 되돌릴 수 없다 — 몸의 깃발은 프리팹이 정한다.
            if ( part._renderFlags.has_value() )
                SW_LOG_ERROR_ID( "CharacterAppearance.BodyRenderFlags", "외형 '%#' 의 몸 부품 '%#' 에 <Render> 를 적을 수 없다 - 몸 프리팹의 메시 컴포넌트에 적는다", _presetID.c_str(), part._partName.c_str() );
            CharacterAppearanceComponentInternal::applyPartSections( manager, getOwner(), body, part, _listBodySection, _presetID ); // 메시 id 도 건다(몸은 이 오브젝트의 형제 컴포넌트다)
            return static_cast<int32>( partIndex );
        }
        SW_LOG_WARNING_ID( "CharacterAppearance.AppearanceNoBodyPart", "Appearance '%#' has no body part (a Skinned part without an owner)", _presetID.c_str() );
        return constant::InvalidIndex::kInt32;
    }

    const AppearanceDatabase* CharacterAppearanceComponent::findDatabase() const
    {
        return _pPreviewDatabase != nullptr ? _pPreviewDatabase : GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
    }

    void CharacterAppearanceComponent::applyBodyShapes( SkeletalMeshComponent& body )
    {
        _bodyShape.evaluate( _state.getResolved(), _bodyPart, body, _presetID );
        // 발 디딤 IK 가 몸을 굽만큼 올리므로(`RigCharacterInput::setFootLift`) 캡슐도 같은 만큼 크다 — 발은 그대로이고 머리가 오른다.
        if ( CharacterControllerComponent* const pController = getOwner().getComponent<CharacterControllerComponent>() )
            pController->setHeightOffset( CharacterHeightSource::FootLift, _bodyShape.getFootLift() );
        // 본 비율이 있을 때만 단계 작업을 등록한다 — 포즈를 쓰는 작업이 둘이면 몸의 군중 공유가 꺼지므로, 비율이 없는 몸은 공유를 지킨다.
        const bool                               bWantsTask = _bodyShape.getProportion().getEntries().empty() == false;
        static constexpr AnimationPhaseTaskTable kProportionTask =
            AnimationPhaseTaskTable::make<&CharacterAppearanceComponent::isPhaseTaskRequestingFrame, &CharacterAppearanceComponent::getProportionPoseAccess,
                                          &CharacterAppearanceComponent::runProportionPhase>()
                .with<&AnimationPhaseTaskTable::_meshDetached, &CharacterAppearanceComponent::onProportionTaskMeshDetached>();
        if ( bWantsTask && _bProportionTask == SW_FALSE )
        {
            _proportionTaskRegistration = body.registerAnimationPhaseTask( kProportionTask, *this );
            _bProportionTask            = SW_TRUE;
        }
        else if ( bWantsTask == false && _bProportionTask == SW_TRUE )
        {
            _proportionTaskRegistration.reset();
            _bProportionTask = SW_FALSE;
        }
        body.markPoseDirty(); // 비율이 바뀌면 쉬는 몸도 포즈를 다시 만든다
    }

    bool CharacterAppearanceComponent::releaseDetachedPart( GameObjectManager& manager, GameObject& object, const SpawnedPart& spawned, const vector<AppearanceDetachEvent>& listDetachEvent )
    {
        if ( spawned._bSocketPart == SW_FALSE )
            return false;
        for ( const AppearanceDetachEvent& detachEvent : listDetachEvent )
        {
            const ResolvedDetachedPart& detached  = detachEvent._part;
            const bool                  bSamePart = detached._owner == spawned._owner && detached._partName == spawned._partName && detached._asset == spawned._asset;
            if ( bSamePart == false )
                continue;
            SocketAttachmentComponent* pBinding = object.getComponent<SocketAttachmentComponent>();
            if ( pBinding != nullptr && pBinding->release( SocketReleaseMode::Physics, detached._impulse ) )
            {
                const bool bDebris = detached._breakMode == AppearanceBreakMode::Debris;
                if ( bDebris )
                    CharacterAppearanceComponentInternal::breakReleasedPart( object, spawned._partName, detached._breakStrain, detached._impulse.getLength(), _presetID );
                _releasedParts.add( manager, spawned, bDebris ? detached._breakStrain : 0.0f );
                return true;
            }
            SW_LOG_WARNING_ID( "CharacterAppearance.AppearancePartFellOff", "Appearance '%#' part '%#' fell off but has no physics body to release onto - removed", _presetID.c_str(), spawned._partName.c_str() );
            return false;
        }
        return false;
    }

    void CharacterAppearanceComponent::severDetachedRegions( const vector<AppearanceDetachEvent>& listDetachEvent ) const
    {
        for ( const AppearanceDetachEvent& detachEvent : listDetachEvent )
        {
            const ResolvedDetachedPart& detached = detachEvent._part;
            if ( detached._breakMode != AppearanceBreakMode::Sever )
                continue;
            SkeletalDismembermentComponent* const pBody = getOwner().getComponent<SkeletalDismembermentComponent>();
            if ( pBody == nullptr )
            {
                SW_LOG_ERROR_ID( "CharacterAppearance.SeverWithoutDismemberment", "외형 '%#' 의 부품 '%#' 은 breakMode=Sever 인데 같은 오브젝트에 SkeletalDismembermentComponent 가 없다 - 영역 '%#' 을 자르지 못한다",
                                 _presetID.c_str(), detached._partName.c_str(), detached._severRegion.c_str() );
                continue;
            }
            (void)pBody->severRegion( detached._severRegion, detached._impulse ); // false 는 연령 설정 · 이미 잘림이다. 없는 영역은 절단 컴포넌트가 알린다
        }
    }

    void CharacterAppearanceComponent::applyEquipmentMotions()
    {
        const ResolvedAppearance& resolved = _state.getResolved();
        vector<hashed_string>     listMotionSet;
        hashed_string             newMontage{}; // 한꺼번에 여럿을 끼면 칸 차례의 마지막 하나다
        for ( const ResolvedAppearance::EquipmentMotion& motion : resolved._listMotion )
        {
            if ( motion._motionSet.empty() == false )
                listMotionSet.push_back( motion._motionSet );
            const AppearanceSlotItem* const pBefore    = VectorUtil::findBy<&AppearanceSlotItem::_slot>( _listDressedItem, motion._slot );
            const bool                      bNewlyWorn = pBefore == nullptr || pBefore->_itemID != motion._itemID;
            if ( bNewlyWorn && motion._equipMontage.empty() == false )
                newMontage = motion._equipMontage;
        }
        _listDressedItem                           = resolved._listSlotItem;
        SkeletalAnimatorComponent* const pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator == nullptr )
            return;
        pAnimator->setAnimationSetOverrides( std::move( listMotionSet ) );
        // 처음 입거나 상태를 되돌린 조립(`_assembledKey` 가 비었다)은 끼는 동작이 아니다.
        if ( newMontage.empty() || _assembledKey.has_value() == false )
            return;
        InteractorComponent::playMontage( getOwner(), newMontage, LoopMode::Once, _equipResumeState );
        _equipMontage = newMontage;
        setCanEverTick( true );
    }

    void CharacterAppearanceComponent::updateEquipMontage()
    {
        if ( _equipMontage.empty() )
            return;
        const SkeletalAnimatorComponent* const pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator != nullptr && pAnimator->isWaitingForAnimationAssets() )
            return; // 미룬 재생이 아직 시작하지 않았다
        const bool bPlaying = pAnimator != nullptr && pAnimator->getCurrentStateName() == _equipMontage;
        if ( bPlaying && pAnimator->getGraphPlayer().getPlayer().hasFinished() == false )
            return;
        if ( bPlaying )
            InteractorComponent::restoreMontage( getOwner(), _equipResumeState );
        _equipMontage     = hashed_string{};
        _equipResumeState = hashed_string{};
    }

    GameObject* CharacterAppearanceComponent::spawnSkinnedPart( GameObjectManager& manager, SkeletalMeshComponent& body, SceneComponent* pBodyScene, const ResolvedPart& part,
                                                                vector<TComponentHandle<MeshSectionComponent>>& outListSection )
    {
        // 스킨드 부품이다. 몸의 자식이 되고 위치는 몸과 같다. 자기 리그가 없으면 몸을 리더로 따르고(옷, 머리카락), 있으면 자기 스켈레톤을
        // 그 리그가 움직인다(스프링 망토 — 리그의 `Body` 유닛이 이 몸이다).
        using Internal                  = CharacterAppearanceComponentInternal;
        SkeletalMeshComponent* pSkinned = Internal::createPartObject<SkeletalMeshComponent>( manager, part._partName );
        if ( pSkinned == nullptr )
            return nullptr;
        GameObject& owner = pSkinned->getOwner();
        if ( _assembledKey.has_value() )
            pSkinned->setAppearDuration( Duration::zero() ); // 갈아입은 부품은 옛 부품과 한 프레임에 바뀐다. 서서히 나타나면 그동안 몸의 구멍이 비친다
        pSkinned->setSkeletonPath( part._skeleton.empty() ? string_view( body.getSkeletonPath() ) : string_view( part._skeleton.c_str() ) );
        if ( part._material.empty() == false )
            pSkinned->setMaterialPath( part._material.view() );
        // 메시 id 는 구간과 함께 건다(`applyPartSections`). 새 오브젝트라 지울 것이 없다. 구간 컴포넌트는 부품 오브젝트와 함께 사라지고, 다시 조립할 때 구간 머티리얼만 바뀌면 이 목록으로 고친다(`syncParts`).
        outListSection.clear();
        Internal::applyPartSections( manager, owner, *pSkinned, part, outListSection, _presetID );
        if ( part._rig.empty() )
        {
            // 군중 공유는 몸을 따른다 — 몸이 묶음을 나누면 부품도 같은 클립 · 위상의 자기 묶음을 나눈다(`AnimationCrowd::joinFollowerBucket`). 값의 기준은 몸 프리팹이다.
            pSkinned->setShareCrowdPose( body.shouldShareCrowdPose() );
            pSkinned->setLeaderPose( &body );
        }
        else
        {
            PoseModifierComponent* pRig = owner.addComponent<PoseModifierComponent>();
            if ( pRig == nullptr )
            {
                manager.destroyGameObject( &owner );
                return nullptr;
            }
            pRig->setRigPath( part._rig.view() );
            pRig->linkUnit( hashed_string( kBodyRigUnit ), &body );
            // 소켓을 적었으면 부품을 몸 바인드 포즈의 그 소켓 자리에 둔다 — 리그가 돌지 않는 곳(플레이 없는 미리보기)에서도 제자리에 보인다.
            // 회전은 두지 않는다(리그가 뼈를 그 자리로 끈다).
            float4x4   restInUnit;
            uint32     restUnit    = AppearanceSocketRig::kNoUnit;
            const bool bRestPlaced = part._placement.isEmpty() == false && _rig.tryComputePlacement( part._placement, _socketPose.getBindBones(), restInUnit, restUnit );
            if ( bRestPlaced && restUnit == AppearanceSocketRig::kBodyUnit )
                pSkinned->setLocalPosition( restInUnit.getTranslation() );
            else if ( part._placement.isEmpty() == false )
                SW_LOG_WARNING_ID( "CharacterAppearance.AppearanceRiggedPartNames", "Appearance '%#' rigged part '%#' names no active body socket - it rests at the body origin", _presetID.c_str(), part._partName.c_str() );
        }
        if ( pBodyScene != nullptr )
            (void)pSkinned->attachToComponent( pBodyScene, AttachRule::KeepRelative ); // 붙일 수 없는 부모이면 false 이고, 그 부위는 제자리에 남는다
        return &owner;
    }

    GameObject* CharacterAppearanceComponent::spawnRigidPart( GameObjectManager& manager, const ResolvedPart& part, vector<TComponentHandle<MeshSectionComponent>>& outListSection )
    {
        // 스키닝하지 않는 메시 조각이다(견갑판 · 투구 장식). 몸 뼈 대신 소켓 하나를 따르므로 소켓 부품과 같은 길로 붙인다(`attachSocketParts`).
        using Internal       = CharacterAppearanceComponentInternal;
        MeshComponent* pMesh = Internal::createPartObject<MeshComponent>( manager, part._partName );
        if ( pMesh == nullptr )
            return nullptr;
        GameObject& owner = pMesh->getOwner();
        if ( part._material.empty() == false )
            pMesh->setMaterialPath( part._material.view() );
        outListSection.clear(); // 메시 id 는 구간과 함께 건다(`applyPartSections`)
        Internal::applyPartSections( manager, owner, *pMesh, part, outListSection, _presetID );
        (void)owner.addComponent<SocketAttachmentComponent>();
        return &owner;
    }

    GameObject* CharacterAppearanceComponent::spawnSpritePart( GameObjectManager& manager, const ResolvedPart& part )
    {
        // 2D 종이 인형 조각이다. 클립(`.sprite.xml`)의 첫 프레임을 그리고, 순서는 부품의 `layer` 다. 클립을 넘기는 애니메이터는 붙이지 않는다 — 조각은 몸 소켓을 따라 움직인다.
        SpriteComponent* pSprite = CharacterAppearanceComponentInternal::createPartObject<SpriteComponent>( manager, part._partName );
        if ( pSprite == nullptr )
            return nullptr;
        GameObject& owner = pSprite->getOwner();
        pSprite->setClipPath( part._asset.view() );
        pSprite->setOrderInLayer( part._layer );
        // 스프라이트 머티리얼은 필수 칸이다. 부품이 고르지 않으면 엔진 스프라이트 머티리얼을 적는다(코드로 붙이는 조각이라 씬에 적을 자리가 없다).
        pSprite->setMaterialPath( part._material.empty() ? SpriteRenderUtil::getSpriteMaterialPath().view() : part._material.view() );
        (void)owner.addComponent<SocketAttachmentComponent>();
        return &owner;
    }

    void CharacterAppearanceComponent::refreshKeptPart( GameObjectManager& manager, SpawnedPart& inoutKept )
    {
        GameObject* pObject = manager.resolveGameObject( inoutKept._object );
        if ( inoutKept._bMerged == SW_TRUE || pObject == nullptr )
            return; // 합친 부품은 구간 머티리얼이 메시 해시에 들어가 다시 짓기가 고친다(`applyMergedSections`)
        const ResolvedPart& part = _state.getResolved()._listPart[inoutKept._partIndex];
        // 구간 머티리얼만 바뀐 메시 부품(변형 · 규칙의 구간 교체)은 같은 부품이다 — 다시 만들지 않고 구간만 고친다(같으면 그대로 둔다).
        MeshComponent* pMain = nullptr;
        if ( part.isSkinnedFollower() )
            pMain = pObject->getComponent<SkeletalMeshComponent>();
        else if ( part._type == AppearancePartType::Skinned )
            pMain = pObject->getComponent<MeshComponent>(); // 단단한 조각은 주 메시를 먼저 붙였다(`spawnRigidPart`)
        if ( pMain != nullptr )
            CharacterAppearanceComponentInternal::applyPartSections( manager, *pObject, *pMain, part, inoutKept._listSection, _presetID );
        // 그리기 순서만 바뀐 스프라이트도 같은 부품이다.
        SpriteComponent* pSprite = part._type == AppearancePartType::Sprite ? pObject->getComponent<SpriteComponent>() : nullptr;
        if ( pSprite != nullptr && pSprite->getOrderInLayer() != part._layer )
            pSprite->setOrderInLayer( part._layer );
    }

    bool CharacterAppearanceComponent::syncParts( GameObjectManager& manager, SkeletalMeshComponent& body, int32 bodyPart,
                                                  const vector<AppearanceDetachEvent>& listDetachEvent )
    {
        using Internal = CharacterAppearanceComponentInternal;
        // 부품을 스폰하는 비용(풀이 내주지 못한 부품)이 이 구간에 든다.
        SW_PROFILE_SCOPE( "GT.Appearance.syncParts" );
        bool bAllSpawned = true;
        // 남길 것을 고르고 없어진 것은 지운다. 같은 부품(주인, 이름, 에셋)은 그 오브젝트를 그대로 쓴다. 그래서 무기를 바꿔도 투구는 그대로 남는다.
        const vector<ResolvedPart>& listPart = _state.getResolved()._listPart;
        // 몸이 바뀌면 옛 옷은 그 몸에 맞지 않는다.
        const bool bSameBody = string_view( body.getMeshID() ) == string_view( _dynamicsBodyMesh );
        // 메시가 걸리기 전에 옛 차림으로 돌아오면 그 오브젝트를 그대로 쓴다.
        reclaimOutgoingParts();
        vector<SpawnedPart> listKeep;
        listKeep.reserve( _listSpawnedPart.size() );
        vector<uint8> listPartCovered( listPart.size(), SW_FALSE );
        for ( SpawnedPart& spawned : _listSpawnedPart )
        {
            int32 matched = constant::InvalidIndex::kInt32;
            for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
            {
                const bool bCandidate = listPartCovered[partIndex] == SW_FALSE && static_cast<int32>( partIndex ) != bodyPart;
                if ( bCandidate == false || spawned.matches( listPart[partIndex] ) == false )
                    continue;
                // 합친 부품이었는지도 같아야 같은 부품이다 — 병합을 켜거나 끄면 오브젝트로 두던 부품과 구간으로 두던 부품이 바뀐다.
                if ( ( spawned._bMerged == SW_TRUE ) == isMergedPart( listPart[partIndex], static_cast<int32>( partIndex ) ) )
                {
                    matched = static_cast<int32>( partIndex );
                    break;
                }
            }
            GameObject* pObject = manager.resolveGameObject( spawned._object );
            const bool  bAlive  = spawned._bMerged == SW_TRUE || pObject != nullptr;
            if ( matched < 0 || bAlive == false )
            {
                // 그려지던 스킨드 부품은 새 메시가 걸릴 때까지 그대로 그린다(언리얼 Mutable 의 준비 뒤 교체). 바로 지우면 몸의 구운 메시에서 그 옷이 덮던 자리가 구멍으로 보인다.
                const bool bDrawn    = spawned._bMerged == SW_TRUE ? spawned._listSection.empty() == false : bAlive && spawned._bWorn == SW_TRUE;
                const bool bBodyPart = bSameBody && spawned._bSocketPart == SW_FALSE;
                if ( bBodyPart && bDrawn )
                {
                    spawned._partIndex = constant::InvalidIndex::kUint32; // 새 해석에는 이 부품이 없다
                    _listOutgoingPart.push_back( std::move( spawned ) );
                }
                else if ( pObject == nullptr || releaseDetachedPart( manager, *pObject, spawned, listDetachEvent ) == false )
                {
                    retirePart( manager, spawned, true ); // 바꾼 무기는 쉬게 해 두고 다른 캐릭터가 꺼내 쓴다
                }
                continue;
            }
            listPartCovered[static_cast<size_t>( matched )] = SW_TRUE;
            spawned._partIndex                              = static_cast<uint32>( matched );
            refreshKeptPart( manager, spawned );
            listKeep.push_back( std::move( spawned ) ); // 구간 · 소켓 목록을 옮긴다 — 옛 목록은 바로 아래에서 버린다
        }
        _listSpawnedPart = std::move( listKeep );

        SceneComponent* pBodyScene = body.findOwnerScene();
        for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
        {
            const ResolvedPart& part      = listPart[partIndex];
            const bool          bSkipPart = listPartCovered[partIndex] == SW_TRUE || static_cast<int32>( partIndex ) == bodyPart || part._asset.empty();
            if ( bSkipPart )
                continue;
            GameObject* pObject = nullptr;
            SpawnedPart spawned;
            spawned._owner       = part._owner;
            spawned._partName    = part._partName;
            spawned._asset       = part._asset;
            spawned._material    = part._material;
            spawned._renderFlags = part._renderFlags;
            spawned._partIndex   = static_cast<uint32>( partIndex );
            if ( isMergedPart( part, static_cast<int32>( partIndex ) ) )
            {
                // 몸 메시에 합칠 부품은 오브젝트를 만들지 않는다 — 구간 컴포넌트는 합친 메시를 건 뒤에 생긴다(`applyMergedMeshes`).
                spawned._bMerged     = SW_TRUE;
                spawned._bSocketPart = SW_FALSE;
                _listSpawnedPart.push_back( std::move( spawned ) );
                continue;
            }
            if ( part._type == AppearancePartType::SocketPrefab )
            {
                // 풀에서 꺼낸 부품은 열쇠가 머티리얼을 담아 이미 입었다.
                pObject = manager.getSubsystem<SocketPartPoolSubsystem>().takePart( Internal::makePoolKey( part._asset, part._material, part._renderFlags ) );
                if ( pObject == nullptr )
                    pObject = Internal::spawnSocketPrefab( manager, part._asset, part._material, part._partName );
                spawned._bPooled = SW_TRUE;
            }
            else if ( part.isSkinnedFollower() )
            {
                pObject              = spawnSkinnedPart( manager, body, pBodyScene, part, spawned._listSection );
                spawned._bSocketPart = SW_FALSE;
            }
            else if ( part._type == AppearancePartType::Skinned )
            {
                pObject = spawnRigidPart( manager, part, spawned._listSection ); // 휘지 않는 스킨드 — 소켓 하나를 따르는 단단한 메시
            }
            else if ( part._type == AppearancePartType::Sprite )
            {
                pObject = spawnSpritePart( manager, part );
            }
            if ( pObject == nullptr )
            {
                SW_LOG_WARNING_ID( "CharacterAppearance.AppearancePartCouldNot", "Appearance '%#' part '%#' (%#) could not be spawned", _presetID.c_str(), part._partName.c_str(), part._asset.c_str() );
                bAllSpawned = false;
                continue;
            }
            pObject->setTransient( true ); // 부품은 프리셋 · 장비에서 다시 세운다 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
            spawned._object = pObject->getHandle();
            _listSpawnedPart.push_back( std::move( spawned ) );
        }
        recordDerivedOrder( manager );
        return bAllSpawned;
    }

    void CharacterAppearanceComponent::attachSocketParts( GameObjectManager& manager )
    {
        for ( SpawnedPart& spawned : _listSpawnedPart )
        {
            if ( spawned._bSocketPart == SW_FALSE )
                continue;
            GameObject*                pObject  = manager.resolveGameObject( spawned._object );
            SocketAttachmentComponent* pBinding = pObject != nullptr ? pObject->getComponent<SocketAttachmentComponent>() : nullptr;
            const ResolvedPart&        part     = _state.getResolved()._listPart[spawned._partIndex];
            float4x4                   inUnit;
            uint32                     unitIndex = AppearanceSocketRig::kNoUnit;
            // 이 해석의 소켓 · 오프셋을 부품에 풀어 둔다 — 소켓 표는 조립마다 다시 지어지고 이 함수가 그 뒤에 부른다.
            spawned._placement = _rig.resolvePlacement( part._placement );
            if ( pBinding == nullptr || _rig.tryComputeResolvedPlacement( spawned._placement, _socketPose.getBones(), inUnit, unitIndex ) == false )
            {
                SW_LOG_WARNING_ID( "CharacterAppearance.AppearancePartNoActive", "Appearance '%#' part '%#' has no active socket among its candidates", _presetID.c_str(), part._partName.c_str() );
                continue;
            }
            GameObject* pHolder = manager.resolveGameObject( findUnitHandle( unitIndex ) );
            if ( pHolder == nullptr || pHolder == pObject )
                continue;
            spawned._holderUnit            = unitIndex;
            const hashed_string socketName = CharacterAppearanceComponentInternal::getBindSocketName( part );
            // 같은 holder 와 소켓이면 위치만 고친다. 다시 붙이면 되돌아가기 블렌드가 끊기기 때문이다.
            const bool     bSameSocketBinding = CharacterAppearanceComponentInternal::isBoundTo( *pBinding, pHolder->getHandle(), socketName );
            const float4x4 inHolder           = inUnit * CharacterAppearanceComponentInternal::makeUnitToHolder( *pHolder );
            if ( bSameSocketBinding )
                pBinding->updateSocketTransform( inHolder );
            else
                (void)pBinding->attachToSocket( pHolder, socketName, inHolder ); // 못 붙이면 바인딩이 그대로이고 다음 갱신이 다시 붙인다
        }
    }

    void CharacterAppearanceComponent::linkRigUnits( GameObjectManager& manager )
    {
        PoseModifierComponent* pModifier = getOwner().getComponent<PoseModifierComponent>();
        if ( pModifier == nullptr )
            return;
        vector<hashed_string>        listBound;
        unordered_set<hashed_string> uniqueSetBound; // 묶은 칸 — 목록은 묶은 순서를 들고 집합은 이미 묶었는지 답한다
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            const ResolvedPart& part     = _state.getResolved()._listPart[spawned._partIndex];
            const bool          bRigUnit = spawned._bSocketPart == SW_TRUE && part._owner.empty() == false && part._socketSet.empty() == false;
            if ( bRigUnit == false || ContainerUtil::contains( uniqueSetBound, part._owner ) )
                continue; // 한 칸에 소켓 에셋을 가진 부품이 둘이면 소켓 테이블처럼 첫 부품이 그 칸의 이름을 갖는다
            GameObject*                       pObject = manager.resolveGameObject( spawned._object );
            const shared_ptr<const SocketSet> sockets = _socketCache.loadSharedSocketSet( part._socketSet );
            if ( pObject == nullptr || sockets == nullptr )
                continue; // 소켓 에셋을 읽지 못한 것은 소켓 테이블을 다시 만들 때 이미 알렸다
            pModifier->linkRigidUnit( part._owner, pObject, sockets );
            uniqueSetBound.insert( part._owner );
            listBound.push_back( part._owner );
        }
        for ( const hashed_string& slot : _listRigUnit )
        {
            if ( ContainerUtil::contains( uniqueSetBound, slot ) == false )
                pModifier->linkRigidUnit( slot, nullptr, nullptr );
        }
        _listRigUnit = std::move( listBound );
    }

    void CharacterAppearanceComponent::unlinkRigUnits()
    {
        PoseModifierComponent* pModifier = getOwner().getComponent<PoseModifierComponent>();
        if ( pModifier != nullptr )
        {
            for ( const hashed_string& slot : _listRigUnit )
            {
                pModifier->linkRigidUnit( slot, nullptr, nullptr );
            }
        }
        _listRigUnit.clear();
    }

    void CharacterAppearanceComponent::applyMaterialValues( GameObjectManager& manager, SkeletalMeshComponent& body )
    {
        using Internal                     = CharacterAppearanceComponentInternal;
        const ResolvedAppearance& resolved = _state.getResolved();
        const ResolvedPart*       pBody    = _bodyPart >= 0 ? &resolved._listPart[static_cast<size_t>( _bodyPart )] : nullptr;
        // 지난 조립이 건 값을 먼저 지운다 — 값이 사라진 조립(염색 끄기 · 조건이 깨진 매개변수)에서 살아남는 메시의 인스턴스에 옛 색이 남는다.
        const auto clearApplied = [this]( MeshComponent& mesh, const hashed_string& /*source*/ )
        {
            MaterialInstance* pInstance = mesh.getMaterialInstance().get();
            if ( pInstance == nullptr )
                return;
            for ( const hashed_string& name : _listAppliedMaterialName )
            {
                pInstance->clearParameter( name );
            }
        };
        clearApplied( body, hashed_string{} );
        for ( const TComponentHandle<MeshSectionComponent>& handle : _listBodySection )
        {
            MeshSectionComponent* pSection = manager.resolveComponent( handle );
            if ( pSection != nullptr )
                clearApplied( *pSection, hashed_string{} );
        }
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            forEachPartMesh( manager, spawned, clearApplied );
        }
        _listAppliedMaterialName.clear();
        for ( const ResolvedAppearance::MaterialValue& value : resolved._listMaterialValue )
        {
            (void)VectorUtil::addUnique( _listAppliedMaterialName, value._name );
            // 구간을 적은 값은 그 구간을 그리는 메시에만 건다(@p source 는 그 메시가 그리는 원본 구간 이름) — 부품마다, 구간마다 셰이더 효과를 달리한다.
            const auto applyToMesh = [&value]( MeshComponent& mesh, const hashed_string& source )
            {
                if ( value._section.empty() || value._section == source )
                    Internal::applyParameter( mesh, value );
            };
            const bool bBodyValue = value._owner.empty() && pBody != nullptr && ( value._part.empty() || pBody->_partName == value._part );
            if ( bBodyValue )
            {
                // 몸은 주 메시가 첫 구간을, `_listBodySection` 이 나머지를 원본 구간 이름으로 그린다(합쳐도 몸 구간 이름은 원본이다 — `makeMergePart`).
                applyToMesh( body, pBody->_listSection.empty() ? hashed_string{} : body.getSectionName() );
                for ( const TComponentHandle<MeshSectionComponent>& handle : _listBodySection )
                {
                    MeshSectionComponent* pSection = manager.resolveComponent( handle );
                    if ( pSection != nullptr )
                        applyToMesh( *pSection, pSection->getSectionName() );
                }
            }
            for ( const SpawnedPart& spawned : _listSpawnedPart )
            {
                const bool bOwned = spawned._owner == value._owner && ( value._part.empty() || spawned._partName == value._part );
                if ( bOwned )
                    forEachPartMesh( manager, spawned, applyToMesh );
            }
        }
    }

    void CharacterAppearanceComponent::applyVisibility( GameObjectManager& manager )
    {
        using Internal           = CharacterAppearanceComponentInternal;
        GameObject& ownerObject  = getOwner();
        const bool  bFirstPerson = _bSeenInFirstPerson == SW_TRUE;
        Internal::forEachMesh( ownerObject, [this, bFirstPerson]( MeshComponent& mesh )
        {
            mesh.setVisible( _bPartsVisible );
            mesh.setFirstPersonView( bFirstPerson ); // 조립이 새로 붙인 구간 컴포넌트도 지금 시점을 따른다
        } );
        const auto applyToPart = [this, &manager, bFirstPerson]( SpawnedPart& spawned )
        {
            // 숨기는 칸의 부품은 몸이 보여도 숨긴다(1인칭의 머리 · 손 무기).
            const hashed_string& owner    = spawned._owner;
            const bool           bVisible = _bPartsVisible && ( owner.empty() || VectorUtil::contains( _listHiddenSlot, owner ) == false );
            if ( isAwaitingFit( spawned ) == false )
                spawned._bWorn = SW_TRUE;
            const bool bDrawn       = bVisible && spawned._bWorn == SW_TRUE;
            const bool bOwnerHidden = bFirstPerson && owner.empty() == false && VectorUtil::contains( _listFirstPersonHiddenSlot, owner );
            const bool bReplaced    = bFirstPerson && owner.empty() == false && VectorUtil::contains( _listViewModelSlot, owner );
            forEachPartMesh( manager, spawned, [&spawned, bDrawn, bFirstPerson, bOwnerHidden, bReplaced]( MeshComponent& mesh, const hashed_string& /*source*/ )
            {
                if ( spawned._renderFlags.has_value() )
                    mesh.setRenderFlags( *spawned._renderFlags );
                mesh.setVisible( bDrawn );
                mesh.setFirstPersonView( bFirstPerson );
                mesh.setHiddenFromMainView( bOwnerHidden || bReplaced, bReplaced == false );
            } );
            // 숨긴 동안 그 리그는 그리지 않는 유닛이라 쉬었을 수 있다 — 다시 보이는 순간 옛 입자 자리에서 튀지 않게 지금 포즈에서 다시 시작한다.
            if ( bVisible && spawned._bShown == SW_FALSE )
                restartPartDynamics( manager, spawned );
            spawned._bShown = bVisible ? SW_TRUE : SW_FALSE;
        };
        for ( SpawnedPart& spawned : _listSpawnedPart )
        {
            applyToPart( spawned );
        }
        for ( SpawnedPart& outgoing : _listOutgoingPart )
        {
            applyToPart( outgoing );
        }
    }

    void CharacterAppearanceComponent::rebuildSurface( uint32 fitRegionCount )
    {
        _surface.rebuild( _surfaceChannelsPath, fitRegionCount, static_cast<uint32>( _state.getResolved()._listPart.size() ), _presetID );
    }

    void CharacterAppearanceComponent::applySurface( GameObjectManager& manager, bool bForce )
    {
        const bool bUpToDate = bForce == false && _surface.isUploadNeeded() == false;
        if ( _surface.isActive() == false || bUpToDate )
            return;
        const uint64 ownerKey  = getOwner().getHandle().objectID();
        bool         bComplete = true; // 머티리얼이 아직 없는 메시가 있으면 번호를 남기지 않아 다음 틱에 다시 시도한다
        forEachSurfaceMesh( manager, [this, ownerKey, &bComplete]( MeshComponent& mesh, uint32 partIndex )
        { bComplete = _surface.tryUpload( ownerKey, partIndex, mesh ) && bComplete; } );
        if ( bComplete )
            _surface.markUploaded();
    }

    void CharacterAppearanceComponent::applySkinLayers()
    {
        GameObject&            owner = getOwner();
        SkeletalMeshComponent* pBody = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pBody == nullptr )
            return;
        const vector<ResolvedSkinLayer>& listLayer = _state.getResolved()._listSkinLayer;
        const bool                       bNoBake   = _skinBake.getAppliedKey() == 0 && _skinBake.getPendingKey() == 0;
        if ( listLayer.empty() && bNoBake )
            return; // 층이 없고 건 것도 없다 — 머티리얼 인스턴스를 만들지 않는다
        MaterialInstance* pInstance = pBody->getOrCreateMaterialInstance();
        if ( pInstance == nullptr )
            return; // 머티리얼이 아직 없다 — 다음 틱에 다시
        // 번짐은 몸 동작 컴포넌트의 실행 상태다(해석 순서 — 층 목록이 바뀌면 그쪽이 새로 시작한다). 없으면 번짐 없이 굽는다.
        const CharacterBodyDynamicsComponent*             pDynamics = owner.getComponent<CharacterBodyDynamicsComponent>();
        const vector_reference<const SkinLayerSmearState> listSmear = pDynamics != nullptr ? vector_reference<const SkinLayerSmearState>( pDynamics->getSmearStates() ) : vector_reference<const SkinLayerSmearState>{};
        _skinBake.apply( owner.getHandle().objectID(), _state.getResolvedSerial(), listLayer, listSmear, _skinBakeResolution, *pInstance );
    }

    void CharacterAppearanceComponent::refreshSocketTransforms( const SkeletalMeshComponent& body )
    {
        GameObjectManager* pManager = findMutableManager();
        const bool         bNeeded  = pManager != nullptr && isSocketPlacementStale( body );
        if ( bNeeded == false || _socketPose.resolve( body ) == false )
            return;
        optional<float4x4> unitToOwner; // 몸에 붙은 소켓 부품이 있을 때만, 한 번만 만든다
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            if ( spawned._bSocketPart == SW_FALSE || spawned._holderUnit != AppearanceSocketRig::kBodyUnit )
                continue;
            GameObject*                pObject  = pManager->resolveGameObject( spawned._object );
            SocketAttachmentComponent* pBinding = pObject != nullptr ? pObject->getComponent<SocketAttachmentComponent>() : nullptr;
            float4x4                   inUnit;
            uint32                     unitIndex = AppearanceSocketRig::kNoUnit;
            if ( pBinding == nullptr || _rig.tryComputeResolvedPlacement( spawned._placement, _socketPose.getBones(), inUnit, unitIndex ) == false )
                continue;
            if ( unitToOwner.has_value() == false )
                unitToOwner = CharacterAppearanceComponentInternal::makeUnitToHolder( getOwner() );
            pBinding->updateSocketTransform( inUnit * *unitToOwner );
        }
    }

    // ------------------------------------------------------------------------------
    // 베이크한 메시(체형 · 피팅)
    // ------------------------------------------------------------------------------
    void CharacterAppearanceComponent::requestMeshAssembly( GameObjectManager& manager )
    {
        SW_PROFILE_SCOPE( "GT.Appearance.assemble.requestMeshes" );
        manager.getPrimitiveRegistry().removeAssetWaiter( this );
        const ResolvedAppearance& resolved       = _state.getResolved();
        const ResolvedPart*       pBodyPart      = _bodyPart >= 0 ? &resolved._listPart[static_cast<size_t>( _bodyPart )] : nullptr;
        const bool                bHasTables     = pBodyPart != nullptr && pBodyPart->_fitTables.empty() == false;
        const bool                bBakes         = bHasTables || resolved._listMorph.empty() == false || _bodyShape.getMorphs().empty() == false || hasMergedParts() || _meshAssembly.isMergedApplied();
        const bool                bNothingToBake = bBakes == false && _meshAssembly.isBakedApplied() == false; // 베이크하지도 않고 되돌릴 것도 없다(대부분의 캐릭터)
        if ( pBodyPart == nullptr || bNothingToBake )
        {
            _meshAssembly.cancel();
            retireOutgoingParts( manager ); // 기다릴 메시가 없다
            return;
        }

        // 몸이 먼저, 그 뒤 몸을 따르는 스킨드 부품.
        vector<uint32> listPartIndex;
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            if ( spawned._bSocketPart == SW_FALSE )
                listPartIndex.push_back( spawned._partIndex );
        }
        // 몸 뒤 부품은 해석 순서(부품 번호)로 세운다 — 생성된 부품 목록은 교체 이력 순(남은 것 뒤에 새것)이라, 같은 차림으로 돌아와도 실린 순서가 달라
        // 구운 메시 캐시 키(실린 순서로 섞는다)가 갈려 다시 구웠다. 처음 지을 때와 같은 순서라 키와 합친 메시의 부품 순서가 차림 하나에 하나다.
        VectorUtil::sort( listPartIndex );
        listPartIndex.insert( listPartIndex.begin(), static_cast<uint32>( _bodyPart ) );
        _meshAssembly.request( resolved, _bodyPart, listPartIndex, _presetID );
        // 처음 합치는 몸은 합친 메시가 걸릴 때까지 그리지 않는다 — 원본 몸(LOD 없음)을 한 프레임이라도 그리면 대량 스폰이 스킨 변형 풀을 넘친다(`isMergedMeshAwaited`).
        // 소켓 작업은 조립(`registerSocketTask`)이 이 앞에서 몸 유닛에 걸었다 — 그 작업의 준비 질의가 기다림을 푼다.
        SkeletalMeshComponent* pBodyUnit = findSkinnedUnit( manager, static_cast<uint32>( _bodyPart ) );
        // 이미 입고 있던 몸은 숨기지 않는다. 맨몸에 합칠 옷을 처음 입혀도 걸릴 때까지 지난 모습을 그린다.
        const bool bFirstMerge = _assembledKey.has_value() == false && isAwaitingMergedMesh();
        if ( pBodyUnit != nullptr && bFirstMerge )
            pBodyUnit->markAnimationAssetsPending();
        // 씬의 에셋 대기 목록에 건다 — 도착 단계가 받아 걸고, 자동화의 "에셋 일 0"(`Assets.Pending`)이 그동안 사진을 미룬다(옷이 숨은 몸이 찍히지 않게).
        manager.getPrimitiveRegistry().addAssetWaiter( this, &CharacterAppearanceComponent::waitMeshAssembly );
    }

    bool CharacterAppearanceComponent::waitMeshAssembly( Component& component, GameSeconds /*deltaTime*/ )
    {
        // 이 함수를 거는 것은 외형 컴포넌트 자신뿐이다(`requestMeshAssembly`).
        CharacterAppearanceComponent& self     = static_cast<CharacterAppearanceComponent&>( component );
        GameObjectManager*            pManager = self.findMutableManager();
        AppearanceJobSystem*          pJobs    = pManager != nullptr ? pManager->findFrameSystem<AppearanceJobSystem>() : nullptr;
        if ( pJobs == nullptr || self._meshAssembly.isAwaiting() == false )
            return false;
        // 걸음은 같은 프레임의 틱 뒤 큐(`ApplyPrePhysics`)가 예산 안에서 한다 — 유닛의 메시 · 구간 컴포넌트를 바꾸는 일은 대기 목록을 도는 중에 하지 않는다.
        // 걸 때까지 대기 목록에 남아 "에셋 일 0" 이 이 조립을 센다.
        if ( self._meshAssembly.tryQueueStep() )
            pJobs->enqueue( self );
        return true;
    }

    bool CharacterAppearanceComponent::runMeshAssemblyStep( GameObjectManager& manager, bool bLimited )
    {
        if ( _meshAssembly.takeQueuedStep() == false )
            return false;
        if ( _meshAssembly.isBuildStarted() )
        {
            manager.getPrimitiveRegistry().removeAssetWaiter( this );
            applyMeshAssembly( manager, bLimited );
            return true;
        }
        vector<uint32> listMergePart; // 합칠 부품은 몸과 스폰한 합친 부품이다. 합친 부품이 없으면 몸도 합치지 않는다
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            if ( spawned._bMerged == SW_TRUE )
                listMergePart.push_back( spawned._partIndex );
        }
        if ( listMergePart.empty() == false )
            listMergePart.push_back( static_cast<uint32>( _bodyPart ) );
        _meshAssembly.startBuild( _state.getResolved(), _bodyPart, _bodyShape.getMorphs(), _socketPose.getBindBones(), listMergePart, _pPreviewDatabase != nullptr, _presetID );
        return true;
    }

    bool CharacterAppearanceComponent::applyUnitMeshes( GameObjectManager& manager, SkeletalMeshComponent* pBodyUnit, bool bMerged, const CharacterAppearanceMeshBuild& build )
    {
        bool bAnyBaked = false;
        for ( size_t index = 0; index < build._listLoadPartIndex.size(); ++index )
        {
            // 합쳐진 부품(몸 포함)은 호출 앞에서 걸었다.
            if ( bMerged && VectorUtil::contains( build._listMergeLoad, static_cast<uint32>( index ) ) )
                continue;
            const uint32            partIndex = build._listLoadPartIndex[index];
            const shared_ptr<Mesh>& baked     = build._listBaked[index];
            SkeletalMeshComponent*  pUnit     = findSkinnedUnit( manager, partIndex );
            shared_ptr<Mesh>        mesh      = baked != nullptr ? baked : build._listSource[index];
            bAnyBaked                         = bAnyBaked || baked != nullptr;
            // 합쳤던 몸이 합치지 않게 되면 구간 이름을 몸의 첫 `<Section>`(없으면 메시 전체)으로 되돌리고 원본(또는 베이크한 사본)으로 되돌린다.
            // 몸의 구간은 합친 메시에서도 원본 이름이라(`makeMergePart`) 메시를 바꾸기 전에 걸어도 된다.
            const bool bUnmerge = pUnit != nullptr && pUnit == pBodyUnit && _meshAssembly.isMergedApplied();
            if ( bUnmerge )
            {
                const ResolvedPart& body = _state.getResolved()._listPart[partIndex];
                pUnit->setSectionName( body._listSection.empty() ? hashed_string{} : body._listSection.front()._name );
                _meshAssembly.setMergedApplied( false );
            }
            // 지난번에도 원본이었고 이번에도 원본이면 건드리지 않는다(사본 · 군중 묶음을 다시 만들지 않게).
            const bool bUnchanged = baked == nullptr && _meshAssembly.isBakedApplied() == false && bUnmerge == false;
            const bool bApplies   = pUnit != nullptr && mesh != nullptr;
            if ( bApplies && bUnchanged == false )
                pUnit->setSkinSourceMesh( std::move( mesh ) );
        }
        return bAnyBaked;
    }

    void CharacterAppearanceComponent::applyMeshAssembly( GameObjectManager& manager, bool bLimited )
    {
        SW_PROFILE_SCOPE( "GT.Appearance.meshBuild.apply" );
        const shared_ptr<CharacterAppearanceMeshBuild> build = _meshAssembly.takeBuild();
        const CharacterAppearanceMeshBuild&            job   = *build;
        retireOutgoingParts( manager ); // 새 메시를 걸기 전에 거둔다. 합친 옛 구간의 이름은 새 메시에 없다
        // 합친 메시가 있으면 몸 유닛에 건다. 합치지 못했으면(오류는 워커가 남겼다) 몸 원본만 그려지고 아래 부품별 길로 간다.
        SkeletalMeshComponent* pBodyUnit = _bodyPart >= 0 ? findSkinnedUnit( manager, static_cast<uint32>( _bodyPart ) ) : nullptr;
        {
            SW_PROFILE_SCOPE( "GT.Appearance.meshBuild.apply.meshes" );
            const bool bMerged   = job._merged != nullptr && job._listMergePart.empty() == false && pBodyUnit != nullptr && applyMergedMeshes( manager, *pBodyUnit, job );
            const bool bAnyBaked = applyUnitMeshes( manager, pBodyUnit, bMerged, job ) || bMerged;
            _meshAssembly.setBakedApplied( bAnyBaked );
        }
        SW_PROFILE_SCOPE( "GT.Appearance.meshBuild.apply.surface" );
        applyVisibility( manager );
        // 영역 수는 피팅 표의 영역 수다(표가 없으면 영역이 없다). 합친 구간 컴포넌트가 이제 생겼으니 표면도 다시 올린다.
        rebuildSurface( job._tables != nullptr ? static_cast<uint32>( job._tables->getRegions().size() ) : 0 );
        // 메시 걸기와 표면 올리기는 따로도 0.5 ms 를 넘는다. 상한이 있으면 한 프레임에 겹치지 않게 다음 틱(`isUploadNeeded`)이 올린다. 처음 입는 몸은 그때까지 등장 비율이 0 에 가깝다.
        if ( bLimited )
            _surface.requestUpload();
        else
            applySurface( manager, true );
    }

    bool CharacterAppearanceComponent::applyMergedMeshes( GameObjectManager& manager, SkeletalMeshComponent& body, const CharacterAppearanceMeshBuild& build )
    {
        using Internal    = CharacterAppearanceComponentInternal;
        GameObject& owner = getOwner();
        // 몸 유닛에 합친 메시를 걸고, 몸은 자기 첫 조각을 그린다(나머지 몸 구간은 `_listBodySection` 이 원본 이름 그대로 그린다).
        // 옛 구간 이름은 새 메시에 없을 수 있어 먼저 푼다(없는 이름 오류를 남기지 않게).
        const MeshMergePart& bodyMerge = build._listMergePart.front(); // 몸이 로드 0 이라 늘 먼저다
        body.setSectionName( hashed_string{} );
        body.setSkinSourceMesh( build._merged );
        body.setSectionName( bodyMerge._listSection.empty() ? bodyMerge._name : bodyMerge._listSection.front()._name );
        _meshAssembly.setMergedApplied( true );

        // 합친 부품의 조각마다 몸 오브젝트에 구간 컴포넌트를 둔다(있으면 그대로 두고 이름 · 머티리얼만 맞춘다).
        for ( SpawnedPart& spawned : _listSpawnedPart )
        {
            optional<size_t> mergeIndex;
            for ( size_t index = 0; index < build._listMergeLoad.size() && mergeIndex.has_value() == false; ++index )
            {
                if ( build._listLoadPartIndex[build._listMergeLoad[index]] == spawned._partIndex )
                    mergeIndex = index;
            }
            if ( spawned._bMerged == SW_FALSE || mergeIndex.has_value() == false )
                continue;
            Internal::applyMergedSections( manager, owner, build._listMergePart[*mergeIndex], build._resolved._listPart[spawned._partIndex], spawned._listSection, _presetID );
        }
        // 구간 컴포넌트가 이제 생겼으니 염색을 부품마다 다시 입힌다.
        applyMaterialValues( manager, body );
        return true;
    }

    SkeletalMeshComponent* CharacterAppearanceComponent::findSkinnedUnit( GameObjectManager& manager, uint32 partIndex ) const
    {
        if ( static_cast<int32>( partIndex ) == _bodyPart )
            return getOwner().getComponent<SkeletalMeshComponent>();
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            if ( spawned._partIndex != partIndex || spawned._bSocketPart == SW_TRUE )
                continue;
            GameObject* pObject = manager.resolveGameObject( spawned._object );
            return pObject != nullptr ? pObject->getComponent<SkeletalMeshComponent>() : nullptr;
        }
        return nullptr;
    }

    void CharacterAppearanceComponent::registerSocketTask( SkeletalMeshComponent& body )
    {
        const TComponentHandle<SkeletalMeshComponent> bodyHandle{ &body };
        if ( _taskUnit == bodyHandle )
            return;
        // 비율 작업은 `applyBodyShapes` 의 것이다 — 여기서 함께 풀면 같은 조립이 방금 건 비율이 사라진다.
        static constexpr AnimationPhaseTaskTable kSocketTask =
            AnimationPhaseTaskTable::makeWithoutPhases<&CharacterAppearanceComponent::isPhaseTaskRequestingFrame>()
                .with<&AnimationPhaseTaskTable::_assetsReady, &CharacterAppearanceComponent::isOutfitReady>()
                .with<&AnimationPhaseTaskTable::_capture, &CharacterAppearanceComponent::captureSocketPose>()
                .with<&AnimationPhaseTaskTable::_finish, &CharacterAppearanceComponent::refreshSocketTransforms>()
                .with<&AnimationPhaseTaskTable::_finishNeeded, &CharacterAppearanceComponent::isSocketRefreshNeeded>()
                .with<&AnimationPhaseTaskTable::_meshDetached, &CharacterAppearanceComponent::onSocketTaskMeshDetached>();
        _socketTaskRegistration = body.registerAnimationPhaseTask( kSocketTask, *this );
        _taskUnit               = bodyHandle;
    }

    void CharacterAppearanceComponent::unregisterSocketTask()
    {
        // 유닛이 먼저 사라졌으면 구독은 이미 무효다 — 푸는 것이 할 일 없이 끝난다.
        _taskUnit = TComponentHandle<SkeletalMeshComponent>{};
        _socketTaskRegistration.reset();
        _proportionTaskRegistration.reset();
        _bProportionTask = SW_FALSE;
    }

    GameObjectHandle CharacterAppearanceComponent::findUnitHandle( uint32 unitIndex ) const
    {
        const GameObject&      owner       = getOwner();
        const GameObjectHandle ownerHandle = owner.getHandle();
        if ( unitIndex == AppearanceSocketRig::kBodyUnit )
            return ownerHandle;
        const optional<uint32> partIndex = _rig.getUnitPart( unitIndex );
        for ( const SpawnedPart& spawned : _listSpawnedPart )
        {
            if ( partIndex == spawned._partIndex )
                return spawned._bMerged == SW_TRUE ? ownerHandle : spawned._object; // 합친 부품은 몸 유닛이 그린다
        }
        return GameObjectHandle{};
    }
} // namespace sw
