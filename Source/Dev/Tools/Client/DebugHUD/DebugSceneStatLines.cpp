#include "pch.h"

#include "Dev/Tools/Client/DebugHUD/DebugSceneStatLines.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Engine/Audio/AudioPublishedState.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Diagnostics/FrameDebugDrawEvent.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"

#include "Foundation/Network/Message/NetStatsReport.h"

namespace sw
{
    namespace
    {
        struct DebugSceneStatLinesInternal
        {
            struct TickCost
            {
                hashed_string _name;
                uint64        _nanos{ 0 };
                uint32        _count{ 0 };
            };

            /** @brief 레벨 하나가 쓰는 메시 · 텍스처 메모리와 검증 오류입니다. */
            struct LevelCost
            {
                string                  _name;
                vector<const Mesh*>     _listMesh; ///< 메모리를 세기 전에 겹침을 걷는다
                uint32                  _errorCount{ 0 };
                vector<const Material*> _listMaterial{}; ///< 텍스처를 세기 전에 겹침을 걷는다
            };

            /** @brief @p listMaterial 이 적은 텍스처의 캐시 키를 겹침 없이 모읍니다. 인스턴스가 덮어쓴 텍스처는 세지 않는다. */
            static void collectTextureKeys( vector<const Material*>& inoutListMaterial, vector<string>& outListKey )
            {
                VectorUtil::sortUnique( inoutListMaterial );
                outListKey.clear();
                for ( const Material* const pMaterial : inoutListMaterial )
                {
                    for ( const MaterialProperty& property : pMaterial->getProperties() )
                    {
                        if ( MaterialPacking::isTextureType( property._type ) && property._assetPath.empty() == false )
                            outListKey.push_back( AssetIndex::toCacheKey( property._assetPath ) );
                    }
                }
                VectorUtil::sortUnique( outListKey );
            }

            /** @brief 이름이 @p name 인 프로파일러 구간의 번호입니다. */
            static optional<uint32> findScope( const FrameProfilerSubsystem& profiler, string_view name )
            {
                const uint32 count = profiler.getScopeCount();
                for ( uint32 slot = 0; slot < count; ++slot )
                {
                    const utf8* const pName = profiler.findScopeName( slot );
                    if ( pName != nullptr && name == string_view( pName ) )
                        return slot;
                }
                return nullopt;
            }

            static uint64 findLastFrameCount( const FrameProfilerSubsystem& profiler, ProfileKey key )
            {
                const optional<uint32> slot = findScope( profiler, key.c_str() );
                return slot.has_value() ? profiler.getLastFrameCount( *slot ) : 0;
            }

            static uint64 findLastFrameNanos( const FrameProfilerSubsystem& profiler, string_view name )
            {
                const optional<uint32> slot = findScope( profiler, name );
                return slot.has_value() ? profiler.getLastFrameNanos( *slot ) : 0;
            }

            /** @brief @p objectID 가 든 하위 레벨의 번호입니다. 어느 하위 레벨도 아니면 0(영속 레벨)입니다. */
            static uint32 findLevelIndex( const SceneSubLevelSubsystem& subLevels, const vector<LevelCost>& listCost, uint64 objectID )
            {
                for ( uint32 index = 1; index < static_cast<uint32>( listCost.size() ); ++index )
                {
                    if ( subLevels.isObjectInSubLevel( listCost[index]._name, objectID ) )
                        return index;
                }
                return 0;
            }

            static void addLevelLine( DebugHUDSectionWriter& writer, const string& level, const utf8* pSuffix, uint64 value )
            {
                string label = level;
                label += pSuffix;
                writer.addLineFormat( label, "%#", value );
            }
        };
    } // namespace

    const DebugSceneStatLines::ObjectCount& DebugSceneStatLines::countObjects( const SceneIterationKey& key, const GameObjectManager& manager )
    {
        static thread_local ObjectCount t_count{};
        const uint64                    generation = manager.getStructureGeneration();
        if ( t_count._structureGeneration != generation )
        {
            t_count = ObjectCount{ generation, 0, 0 };
            manager.forEachGameObject( key, []( const GameObject* pObject )
            {
                if ( pObject == nullptr )
                    return;
                ++t_count._objectCount;
                t_count._componentCount += static_cast<uint32>( pObject->getComponentCount() );
            } );
        }
        return t_count;
    }

    void DebugSceneStatLines::writeLights( DebugHUDSectionWriter& writer, const GameObjectManager& manager, const RenderFrameStats* pStats )
    {
        uint32 lightCount  = 0;
        uint32 shadowCount = 0;
        manager.forEachComponentOfType<LightComponent>( writer.getSceneIterationKey(), [&lightCount, &shadowCount]( const LightComponent* pLight )
        {
            ++lightCount;
            shadowCount += pLight->castsShadow() ? 1u : 0u;
        } );
        writer.addLineFormat( "lights", "%#", lightCount );
        writer.addLineFormat( "shadow casting lights", "%#", shadowCount );
        if ( pStats == nullptr )
            return;
        writer.addLineFormat( "shadow views", "%#", pStats->_shadowViewCount );
        uint32 passCount = 0;
        uint64 drawCount = 0;
        for ( const RenderFrameStats::PassStats& pass : pStats->_listPass )
        {
            if ( string_view( pass._passName ).find( "Shadow" ) == string_view::npos )
                continue;
            ++passCount;
            drawCount += pass._drawCount;
        }
        writer.addLineFormat( "shadow passes", "%# (%# draws)", passCount, drawCount );
    }

    void DebugSceneStatLines::writeParticles( DebugHUDSectionWriter& writer, const GameObjectManager& manager )
    {
        uint32 componentCount = 0;
        uint32 playingCount   = 0;
        uint32 emitterCount   = 0;
        uint64 particleCount  = 0;
        manager.forEachComponentOfType<VFXComponent>( writer.getSceneIterationKey(), [&]( const VFXComponent* pEffect )
        {
            ++componentCount;
            playingCount += pEffect->isPlaying() ? 1u : 0u;
            emitterCount += pEffect->getEmitterCount();
            particleCount += pEffect->getCPUAliveParticleCount();
        } );
        writer.addLineFormat( "effects", "%# (%# playing)", componentCount, playingCount );
        writer.addLineFormat( "emitters", "%#", emitterCount );
        writer.addLineFormat( "CPU particles", "%#", particleCount );
    }

    void DebugSceneStatLines::writeNetwork( DebugHUDSectionWriter& writer, const NetStatsReport* pReport )
    {
        if ( pReport == nullptr )
        {
            writer.addLine( "network", "off" );
            return;
        }
        writer.addLineFormat( "network", "%# connections", pReport->_connectionCount );
        writer.addLineFormat( "sent", "%.1f KiB/s", pReport->_sentBytesPerSecond / static_cast<float32>( constant::memory::kBytesPerKilobyte ) );
        writer.addLineFormat( "received", "%.1f KiB/s", pReport->_receivedBytesPerSecond / static_cast<float32>( constant::memory::kBytesPerKilobyte ) );
        for ( const NetStatsReplicaEntry& replica : pReport->_listReplicaEntry )
        {
            fixed_string<constant::buffer::kMax128> label;
            formatstring( label, "replicated %#", replica._name.c_str() );
            writer.addLineFormat( label.view(), "%# updates, %# bytes", replica._updateCount, replica._byteCount );
        }
    }

    void DebugSceneStatLines::writeAudio( DebugHUDSectionWriter& writer, const AudioEngineStats* pStats )
    {
        if ( pStats == nullptr )
        {
            writer.addLine( "service", "none" );
            return;
        }
        writer.addLineFormat( "voices", "%# (%# real, %# virtual)", pStats->_voiceCount, pStats->_realVoiceCount, pStats->_virtualVoiceCount );
        writer.addLineFormat( "instances", "%#", pStats->_instanceCount );
        writer.addLineFormat( "dropped", "%#", pStats->_droppedEventCount );
    }

    void DebugSceneStatLines::writePhysics( DebugHUDSectionWriter& writer, const ScenePhysicsSubsystem& physics )
    {
        if ( const IPhysicsScene3D* pScene3D = physics.findScene3D() )
            writer.addLineFormat( "bodies 3D", "%#", pScene3D->getBodyCount() );
        if ( const IPhysicsScene2D* pScene2D = physics.findScene2D() )
            writer.addLineFormat( "bodies 2D", "%#", pScene2D->getBodyCount() );
        writer.addLineFormat( "components", "%#", physics.getComponentCount() );
        writer.addLineFormat( "contacts", "%#", static_cast<uint32>( physics.getContacts().getFrameEvents3D().size() + physics.getContacts().getFrameEvents2D().size() ) );
        writer.addLineFormat( "steps", "%#", physics.getStepClock().getStepCount() );
    }

    void DebugSceneStatLines::writeTickCost( DebugHUDSectionWriter& writer, const FrameProfilerSubsystem& profiler, const vector<TypeCount>& listType, size_t maxTypes )
    {
        if ( profiler.isEnabled() == false )
        {
            writer.addLine( "profiler", "off (profile.trace on)" );
            return;
        }
        writer.addLineFormat( "spawned last frame", "%#", DebugSceneStatLinesInternal::findLastFrameCount( profiler, ProfileKey::kObjectsSpawned ) );
        writer.addLineFormat( "destroyed last frame", "%#", DebugSceneStatLinesInternal::findLastFrameCount( profiler, ProfileKey::kObjectsDestroyed ) );
        vector<DebugSceneStatLinesInternal::TickCost> listCost;
        for ( const TypeCount& type : listType )
        {
            const uint64 nanos = DebugSceneStatLinesInternal::findLastFrameNanos( profiler, TickBatchUtil::makeScopeName( type._name.c_str() ).view() );
            if ( nanos > 0 )
                listCost.push_back( DebugSceneStatLinesInternal::TickCost{ type._name, nanos, type._tickingCount } );
        }
        VectorUtil::sort( listCost, []( const DebugSceneStatLinesInternal::TickCost& left, const DebugSceneStatLinesInternal::TickCost& right )
        {
            if ( left._nanos != right._nanos )
                return left._nanos > right._nanos;
            return string_view( left._name.c_str() ) < string_view( right._name.c_str() );
        } );
        for ( size_t index = 0; index < writer.getShownCount( listCost.size(), maxTypes ); ++index )
        {
            const DebugSceneStatLinesInternal::TickCost& cost = listCost[index];
            fixed_string<constant::buffer::kMax256>      label;
            formatstring( label, "tick %#", cost._name.c_str() );
            writer.addLineFormat( label.view(), "%.3f ms (%#)", static_cast<float64>( cost._nanos ) / constant::time::kNanosecondsPerMillisecond, cost._count );
        }
    }

    void DebugSceneStatLines::collectLevelDrawCosts( [[maybe_unused]] const vector<SceneDrawRecord>& listDraw, [[maybe_unused]] const vector<uint32>& listLevel, [[maybe_unused]] uint32 levelCount, vector<DebugLevelDrawCost>& outListCost )
    {
        outListCost.clear();
#if defined( SW_DO_CHECKS )
        outListCost.resize( levelCount );
        vector<vector<uint64>> listBatchKey;
        listBatchKey.resize( levelCount );
        for ( size_t index = 0; index < listDraw.size() && index < listLevel.size(); ++index )
        {
            const uint32 level = listLevel[index];
            if ( level >= levelCount )
                continue;
            outListCost[level]._triangleCount += listDraw[index]._triangleCount;
            listBatchKey[level].push_back( listDraw[index]._batchKey );
        }
        for ( uint32 level = 0; level < levelCount; ++level )
        {
            VectorUtil::sortUnique( listBatchKey[level] );
            outListCost[level]._drawCount = static_cast<uint32>( listBatchKey[level].size() );
        }
#endif
    }

    void DebugSceneStatLines::writeLevelCosts( DebugHUDSectionWriter& writer, Scene& scene, const vector<string>& listSubLevelName, [[maybe_unused]] bool bMergeAcrossMaterials )
    {
        const GameObjectManager* const pManager = Scene::findObjectManager( &scene );
        if ( pManager == nullptr )
            return;
        const SceneSubLevelSubsystem&                  subLevels = pManager->getSubsystem<SceneSubLevelSubsystem>();
        vector<DebugSceneStatLinesInternal::LevelCost> listCost;
        listCost.push_back( { "persistent", {}, 0 } );
        for ( const string& name : listSubLevelName )
        {
            listCost.push_back( { name, {}, 0 } );
        }
        // 메시는 늦게 도착해 씬 구조 판으로 캐시하지 않고 갱신(4 Hz)마다 센다.
        pManager->forEachComponentOfType<MeshComponent>( writer.getSceneIterationKey(), [&subLevels, &listCost]( const MeshComponent* pComponent )
        {
            const Mesh* const pMesh = pComponent->getRawMesh();
            if ( pMesh == nullptr )
                return;
            DebugSceneStatLinesInternal::LevelCost& cost = listCost[DebugSceneStatLinesInternal::findLevelIndex( subLevels, listCost, pComponent->getOwner().getObjectID() )];
            cost._listMesh.push_back( pMesh );
            const Material* const pMaterial = pComponent->getDrawMaterial();
            if ( pMaterial != nullptr )
                cost._listMaterial.push_back( pMaterial );
        } );
        // 텍스처 크기는 캐시가 계산한 논리 바이트를 그대로 쓴다(메모리 스냅숏과 같은 수).
        unordered_map<string, uint64> mapTextureBytes;
        AssetManager* const           pAssets = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        if ( pAssets != nullptr )
        {
            vector<AssetMemoryEntry> listEntry;
            pAssets->getAssetCache<TextureCache>().collectMemoryEntries( listEntry );
            for ( const AssetMemoryEntry& entry : listEntry )
            {
                mapTextureBytes.emplace( entry._path, entry._gpuBytes );
            }
        }
        const SceneValidationIssuesSubsystem* const pIssues = pManager->getSceneScope().find<SceneValidationIssuesSubsystem>();
        if ( pIssues != nullptr )
        {
            vector<ValidationIssue> listIssue;
            pIssues->collectIssues( listIssue );
            for ( const ValidationIssue& issue : listIssue )
            {
                if ( issue._severity == LogLevel::Error )
                    ++listCost[DebugSceneStatLinesInternal::findLevelIndex( subLevels, listCost, issue._sourceID )]._errorCount;
            }
        }
#if defined( SW_DO_CHECKS )
        vector<SceneDrawRecord> listDraw;
        GPUSceneBuilder::collectMainViewDraws( scene, bMergeAcrossMaterials, listDraw );
        vector<uint32> listLevel;
        listLevel.reserve( listDraw.size() );
        for ( const SceneDrawRecord& draw : listDraw )
        {
            listLevel.push_back( DebugSceneStatLinesInternal::findLevelIndex( subLevels, listCost, draw._objectID ) );
        }
        vector<DebugLevelDrawCost> listDrawCost;
        collectLevelDrawCosts( listDraw, listLevel, static_cast<uint32>( listCost.size() ), listDrawCost );
#endif
        for ( size_t index = 0; index < listCost.size(); ++index )
        {
            DebugSceneStatLinesInternal::LevelCost& cost = listCost[index];
            VectorUtil::sortUnique( cost._listMesh );
            uint64 meshBytes = 0;
            for ( const Mesh* const pMesh : cost._listMesh )
            {
                meshBytes += pMesh->getCPUVertexBytes() + static_cast<uint64>( pMesh->getDrawIndexCount() ) * sizeof( uint32 );
            }
#if defined( SW_DO_CHECKS )
            DebugSceneStatLinesInternal::addLevelLine( writer, cost._name, " draws", listDrawCost[index]._drawCount );
            DebugSceneStatLinesInternal::addLevelLine( writer, cost._name, " triangles", listDrawCost[index]._triangleCount );
#endif
            DebugSceneStatLinesInternal::addLevelLine( writer, cost._name, " mesh KiB", meshBytes / constant::memory::kBytesPerKilobyte );
            vector<string> listTextureKey;
            DebugSceneStatLinesInternal::collectTextureKeys( cost._listMaterial, listTextureKey );
            uint64 textureBytes = 0;
            for ( const string& key : listTextureKey )
            {
                const auto found = mapTextureBytes.find( key );
                if ( found != mapTextureBytes.end() )
                    textureBytes += found->second;
            }
            DebugSceneStatLinesInternal::addLevelLine( writer, cost._name, " texture KiB", textureBytes / constant::memory::kBytesPerKilobyte );
            DebugSceneStatLinesInternal::addLevelLine( writer, cost._name, " validation errors", cost._errorCount );
        }
    }
} // namespace sw
