/**
 * @file VisualWatches.cpp
 * @brief 보이는 계통(메시 LOD · VFX 풀 · 텍스처 스트리밍 · 머티리얼 파라미터 묶음)의 자동화 감시 값과 개발 명령입니다. 메시 LOD 단계 · 빛 세기는 컴포넌트의 `FUNCTION( Watch )` 다.
 * @details 개발 도구(DevTools)가 짓는 파일이라 배포 엔진에는 없다. 본문은 기능 형식의 공개 조회와, 도구만 보는 비공개 멤버(`kVisualWatchField`)를 읽는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshImpostorComponent.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVisualWatchField{};
        template <>
        constexpr PrivateField<&MeshLODSubsystem::_forcedLOD> kVisualWatchField<struct ForcedLOD>{};
        template <>
        constexpr PrivateField<&MeshLODSubsystem::_bGPUSelectionActive> kVisualWatchField<struct GPUSelectionActive>{};
        template <>
        constexpr PrivateField<&VFXEffectPoolSubsystem::_mapPool> kVisualWatchField<struct EffectPools>{};

        /** @brief 보이는 계통 감시 값과 LOD 판정 확인(보기 모드 LODLevel 의 색을 숫자로 읽는다: 지금 단계 · 화면 크기 · 임계값 · 고른 쪽). */
        struct VisualWatchesInternal
        {
            static constexpr string_view kChannelNames{ "xyzw" };

            /** @brief 감시 값이 받은 에셋 글 @p text(`guid:` 참조나 경로)의 지금 경로입니다. 풀지 못하면 @p outValue 에 까닭을 적고 없음입니다. */
            [[nodiscard]] static optional<string> readAssetText( string_view text, AutomationWatchValue& outValue )
            {
                expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( text );
                if ( target.has_value() )
                    return std::move( target->_path );
                outValue.setText( StringUtil::toString( target.error() ) );
                return nullopt;
            }

            /** @brief 감시 값 `Material.CollectionValue` 입니다. 대상은 묶음(`guid:` 참조나 경로), 키는 `<이름>.<x|y|z|w>` 입니다. 쥔 묶음만 읽습니다(파일을 새로 읽지 않는다 — 핫 리로드가 쥔 묶음을 바꿨는지 본다). */
            [[nodiscard]] static bool tryGetCollectionValue( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const size_t dot = query._key.rfind( '.' );
                if ( dot == string_view::npos || dot + 2 != query._key.size() )
                {
                    outValue.setText( "key must be <parameter>.<x|y|z|w>" );
                    return false;
                }
                const optional<string> collectionPath = readAssetText( query._target, outValue );
                if ( collectionPath.has_value() == false )
                    return false;
                const size_t                                  channel = kChannelNames.find( query._key[dot + 1] );
                const shared_ptr<MaterialParameterCollection> pCollection =
                    channel != string_view::npos ? engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<AssetCache<MaterialParameterCollectionCachePolicy>>().findLive( AssetID{ *collectionPath } ) : nullptr;
                const float4* pValue = pCollection != nullptr ? pCollection->findValue( hashed_string( query._key.substr( 0, dot ) ) ) : nullptr;
                if ( pValue == nullptr )
                {
                    outValue.setText( "no such channel, no material holds the collection, or no such parameter" );
                    return false;
                }
                const float32 arrComponent[] = { pValue->_x, pValue->_y, pValue->_z, pValue->_w };
                outValue.setNumber( arrComponent[channel] );
                return true;
            }

            /**
             * @brief 컴포넌트 하나의 LOD 판정을 한 줄로 설명합니다. 고르기가 읽은 칸 사본(`MeshLODSubsystem::getSlotCopies`)의 경계로 잰다.
             * @details `LOD <지금>/<단계 수> screen <화면 크기> allowed error <허용 오차> errors [<단계별 오차>] by <고른 쪽>`. 고른 쪽은 forced(고정 단계) · no-views(뷰 없음, 지난 단계) ·
             *          gpu(GPU 컬링이 인스턴스마다 고른다. 컴포넌트 단계는 쓰지 않는다) · cpu(화면 오차 + 고운 쪽 여유) · section(주 메시를 따른다) · single(단계가 하나)다.
             *          사본이 아직 없으면(뷰 없음 · 이번 프레임에 도착한 메시) 화면 크기는 0, 허용 오차는 무한으로 적는다.
             */
            static string describePick( const MeshLODSubsystem& system, const MeshComponent& component )
            {
                const Mesh* const pMesh = component.getRawMesh();
                if ( pMesh == nullptr )
                    return "no mesh";
                const MeshLODSettings&                        settings     = MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() );
                const vector<MeshLODSubsystem::MeshSlotCopy>& listSlot     = system.getSlotCopies();
                const uint32                                  slot         = component.getPrimitiveIndex();
                float32                                       screenSize   = 0.0f;
                float32                                       allowedError = MathUtil::kMaxFloat;
                if ( slot < listSlot.size() && listSlot[slot]._meshID == pMesh->getContentID() )
                {
                    const MeshLODSubsystem::MeshSlotCopy& copy = listSlot[slot];
                    screenSize                                 = system.getViews().computeScreenSize( copy._center, copy._radius );
                    const float32 worldError                   = system.getViews().computeAllowedError( copy._center, copy._radius, settings.computeErrorNDC() );
                    const bool    bMeasured                    = worldError != MathUtil::kMaxFloat && copy._worldScale > 0.0f;
                    allowedError                               = bMeasured ? worldError / copy._worldScale : worldError; // 단계 오차는 메시 공간이다
                }
                const MeshLODSubsystem::Table            levels{ *pMesh };
                StringBuilder<constant::buffer::kMax512> text;
                text.appendFormat( "LOD %#/%# screen %# allowed error %# errors [", component.getLODIndex(), pMesh->getLODCount(), screenSize, allowedError );
                for ( size_t lodIndex = 0; lodIndex < levels._listError.size(); ++lodIndex )
                {
                    if ( lodIndex != 0 )
                        text.append( ' ' );
                    text.appendFormat( "%#", levels._listError[lodIndex] );
                }
                text.append( "] by " );
                // `MeshLODSubsystem::update` 와 같은 순서로 누가 단계를 정하는지 가른다.
                const int32 forcedLOD   = kVisualWatchField<ForcedLOD>.read( system );
                const bool  bGPUPicks   = kVisualWatchField<GPUSelectionActive>.read( system ) == SW_TRUE && system.needsCPUSelection() == false;
                const bool  bGPUSelects = bGPUPicks && MeshLODSubsystem::isGPUSelectable( *pMesh, component.getSkinSlot() );
                if ( levels._listError.empty() )
                    text.append( "single" );
                else if ( TypeCastUtil::castTo<MeshSectionComponent>( &component ) != nullptr )
                    text.append( "section" );
                else if ( bGPUSelects )
                    text.appendFormat( "gpu (strict pick %#)", levels.selectLOD( allowedError ) );
                else if ( forcedLOD >= 0 )
                    text.appendFormat( "forced %#", forcedLOD );
                else if ( system.hasViews() == false )
                    text.append( "no-views" );
                else
                    text.appendFormat( "cpu (strict pick %#, refine hysteresis %#)", levels.selectLOD( allowedError ), settings._refineHysteresis );
                return text.toString();
            }

            /** @brief @p object 의 메시 컴포넌트마다 판정 한 줄을 @p inoutReply 에 잇습니다. 메시 컴포넌트가 없으면 false 입니다. */
            static bool describeObject( const GameObject& object, DevCommandReply& inoutReply )
            {
                const GameObjectManager* const pManager = object.getManager();
                if ( pManager == nullptr )
                    return false;
                const MeshLODSubsystem& system = pManager->getSubsystem<MeshLODSubsystem>();
                bool                    bFound = false;
                for ( const Component* pComponent : object.getComponents() )
                {
                    const MeshComponent* pMesh = TypeCastUtil::castTo<MeshComponent>( pComponent );
                    if ( pMesh == nullptr )
                        continue;
                    if ( bFound )
                        inoutReply.append( "; " );
                    inoutReply.append( describePick( system, *pMesh ) );
                    bFound = true;
                }
                return bFound;
            }

            /** @brief `lod.explain <오브젝트>` — 활성 씬에서 그 이름의 오브젝트를 찾아 메시마다 판정을 답한다. */
            static DevCommandResult runExplain( const vector<string>& listArgument )
            {
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::makeFormat( "lod.explain: %#", found.error() );
                DevCommandReply reply = DevCommandReply::okFormat( "%#: ", listArgument[0] );
                if ( describeObject( **found, reply ) == false )
                    return DevCommandFailure::makeFormat( "lod.explain: '%#' has no mesh component", listArgument[0] );
                SW_LOG_INFO_ID( "MeshLOD.Explain", "%#", reply );
                return reply;
            }

            /** @brief 감시 값 `VFX.PoolPlayed` 입니다. 효과 `key`(`guid:` 참조나 경로)를 이 씬에서 튼 수(누적)입니다. */
            [[nodiscard]] static bool tryGetPlayed( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const VFXEffectPoolSubsystem* const pPool      = query.findSceneSubsystem<VFXEffectPoolSubsystem>();
                const optional<string>              effectPath = pPool != nullptr ? readAssetText( query._key, outValue ) : nullopt;
                if ( effectPath.has_value() == false )
                    return false;
                const auto& mapPool = kVisualWatchField<EffectPools>.read( *pPool );
                const auto  found   = mapPool.find( hashed_string( string_view{ *effectPath } ) );
                outValue.setNumber( found != mapPool.end() ? found->second._playCount : 0u );
                return true;
            }

            /** @brief 감시 값 `VFX.PoolSize` 입니다. 효과 `key`(`guid:` 참조나 경로)의 풀이 만든 오브젝트 수입니다. */
            [[nodiscard]] static bool tryGetPoolSize( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const VFXEffectPoolSubsystem* const pPool      = query.findSceneSubsystem<VFXEffectPoolSubsystem>();
                const optional<string>              effectPath = pPool != nullptr ? readAssetText( query._key, outValue ) : nullopt;
                if ( effectPath.has_value() == false )
                    return false;
                const auto& mapPool = kVisualWatchField<EffectPools>.read( *pPool );
                const auto  found   = mapPool.find( hashed_string( string_view{ *effectPath } ) );
                outValue.setNumber( found != mapPool.end() ? static_cast<uint32>( found->second._listEffect.size() ) : 0u );
                return true;
            }

            /** @brief 감시 값 `VFX.ParticlesInBox` 입니다. 대상 효과의 CPU 입자 가운데 월드 상자 key("최소 x y z 최대 x y z") 안에 있는 수입니다. */
            [[nodiscard]] static bool tryGetParticlesInBox( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const VFXComponent* pEffect = query.findTargetComponent<VFXComponent>( outValue );
                if ( pEffect == nullptr )
                    return false;
                float32 arrBound[6]{};
                if ( StringUtil::parseExactFloats( query._key, " ", arrBound, SW_COUNT_OF( arrBound ) ) == false )
                {
                    outValue.setText( "key must be 'minX minY minZ maxX maxY maxZ'" );
                    return false;
                }
                uint32 count = 0;
                for ( uint32 emitterIndex = 0; emitterIndex < pEffect->getEmitterCount(); ++emitterIndex )
                {
                    const float4x4                               world         = pEffect->getEmitterWorldMatrix( emitterIndex );
                    const shared_ptr<const vector<GPUParticle>>& pListParticle = pEffect->getEmitterParticles( emitterIndex );
                    if ( pListParticle == nullptr )
                        continue;
                    for ( const GPUParticle& particle : *pListParticle )
                    {
                        const float3 position = float3::transform( float3{ particle._positionSize._x, particle._positionSize._y, particle._positionSize._z }, world );
                        const bool   bAbove   = position._x >= arrBound[0] && position._y >= arrBound[1] && position._z >= arrBound[2];
                        const bool   bBelow   = position._x <= arrBound[3] && position._y <= arrBound[4] && position._z <= arrBound[5];
                        count += bAbove && bBelow ? 1u : 0u;
                    }
                }
                outValue.setNumber( count );
                return true;
            }

            /** @brief 감시 값 `Texture.StreamingQueueCount` 입니다. 위쪽 밉을 기다리거나 읽는 중이거나 업로드 중인 텍스처 요청 수(텍스처 로드 큐 — `TextureCache::captureStreamingQueue`)입니다. */
            [[nodiscard]] static bool tryGetTextureStreamingQueueCount( const GameObjectManager* pManager, float64& outValue )
            {
                AssetManager* pAssets = pManager != nullptr ? pManager->getSceneEngineSubsystems()._pAssetManager : nullptr;
                if ( pAssets == nullptr )
                    return false;
                const TextureCache::StreamingQueueSnapshot snapshot = pAssets->getAssetCache<TextureCache>().captureStreamingQueue();
                outValue                                            = static_cast<float64>( snapshot._listWaiting.size() + snapshot._readingCount + snapshot._uploadingCount );
                return true;
            }

            /** @brief 감시 값 `Texture.ResidentMegabytes` 입니다. 올라온 파일 텍스처의 밉 바이트 합(MiB)입니다. */
            [[nodiscard]] static bool tryGetTextureResidentMegabytes( const GameObjectManager* pManager, float64& outValue )
            {
                AssetManager* pAssets = pManager != nullptr ? pManager->getSceneEngineSubsystems()._pAssetManager : nullptr;
                if ( pAssets == nullptr )
                    return false;
                outValue = static_cast<float64>( pAssets->getAssetCache<TextureCache>().computeResidentBytes() ) / constant::memory::kBytesPerMegabyte;
                return true;
            }

            /** @brief 감시 값 `Render.Shadow2DSegments` 입니다. 패킷 수집과 같은 길(`collectSubsystemLights`)로 2D 가림막 토막을 모아 셉니다. */
            [[nodiscard]] static bool tryGetShadow2DSegments( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                vector<GPULight> listSegment;
                pManager->collectSubsystemLights( SceneLightPhase::ShadowOccluders, listSegment );
                outValue = static_cast<float64>( listSegment.size() );
                return true;
            }

            /** @brief 감시 값 `Impostor.ShownCount` 입니다. 지금 임포스터로 그리는 수입니다. 컴포넌트가 하나도 없으면 값이 없어 감시 값이 실패합니다(빈 측정으로 통과하지 않는다). */
            [[nodiscard]] static bool tryGetImpostorShownCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr || pManager->getComponentRegistry().getAll<MeshImpostorComponent>().empty() )
                    return false;
                uint32 count = 0;
                for ( const MeshImpostorComponent* pImpostor : pManager->getComponentRegistry().getAll<MeshImpostorComponent>() )
                {
                    // 숨긴 메시(풀에서 대기하는 오브젝트)는 화면에 없다
                    const MeshComponent* const pMesh = pImpostor->getOwner().getComponent<MeshComponent>();
                    count += pImpostor->isShowingImpostor() && pMesh != nullptr && pMesh->isVisible() ? 1u : 0u;
                }
                outValue = static_cast<float64>( count );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( MeshLODExplain, "lod.explain", "lod.explain <object>",
                    "Explain the LOD pick of an object's meshes: current level, screen size, thresholds and who picks (cpu, gpu, forced, section)", &VisualWatchesInternal::runExplain );

    SW_AUTOMATION_QUERY_WATCH( vfxPoolPlayed, "VFX.PoolPlayed", "Times the pooled one-shot effect at path key played in this scene (cumulative)", &VisualWatchesInternal::tryGetPlayed, false,
                               true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( vfxPoolSize, "VFX.PoolSize", "Objects the pool of the one-shot effect at path key has made", &VisualWatchesInternal::tryGetPoolSize, false, true, Simulation );

    SW_AUTOMATION_QUERY_WATCH( vfxParticlesInBox, "VFX.ParticlesInBox", "CPU particles of the target's effect inside the world box key 'minX minY minZ maxX maxY maxZ'",
                               &VisualWatchesInternal::tryGetParticlesInBox, true, true, DrawnFrame );

    SW_AUTOMATION_WATCH( textureStreamingQueueCount, "Texture.StreamingQueueCount",
                         "Texture mip requests waiting, reading or uploading (the texture load queue, ordered by streaming priority then screen size; world.streamqueue lists them)",
                         &VisualWatchesInternal::tryGetTextureStreamingQueueCount, Render );

    SW_AUTOMATION_WATCH( textureResidentMegabytes, "Texture.ResidentMegabytes", "GPU megabytes of the file textures in the texture cache (resident mips only)",
                         &VisualWatchesInternal::tryGetTextureResidentMegabytes, Render );

    SW_AUTOMATION_WATCH( renderShadow2DSegments, "Render.Shadow2DSegments", "2D shadow occluder segments the scene adds to the light list (a box caster adds 4)",
                         &VisualWatchesInternal::tryGetShadow2DSegments, Simulation );

    SW_AUTOMATION_WATCH( impostorShownCount, "Impostor.ShownCount", "Meshes of the scene currently drawn as impostor cards", &VisualWatchesInternal::tryGetImpostorShownCount, Simulation );

    SW_AUTOMATION_QUERY_WATCH( materialCollectionValue, "Material.CollectionValue",
                               "Value channel of a material parameter collection a material holds (target = collection path, key = <parameter>.<x|y|z|w>)",
                               &VisualWatchesInternal::tryGetCollectionValue, true, true, Simulation );
} // namespace sw
