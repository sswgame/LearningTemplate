/**
 * @file EnvironmentWatches.cpp
 * @brief 환경 계통(표면 발자국 · 변형 · 물 · 부력 · 배 · 지형 편집 · 지형 충돌 · 수풀 영향 · 바람)의 자동화 감시 값과 개발 명령입니다.
 * @details 개발 도구(DevTools)가 짓는 파일이라 배포 엔진에는 없다. 본문은 기능 형식의 공개 조회와 비공개 칸(`PrivateField`)만 읽는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Environment/EnvironmentUtil.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Foliage/FoliageInfluencerComponent.h"
#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Environment/Surface/GroundSurfaceComponent.h"
#include "Engine/World/Environment/Surface/SurfaceDeformGrid.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceFootprintSubsystem.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainMeshBuilder.h"
#include "Engine/World/Environment/Water/BoatComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Field/WindComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kEnvironmentWatchField{};
        template <>
        constexpr PrivateField<&SurfaceDeformSubsystem::_grid> kEnvironmentWatchField<struct DeformGrid>{};
        template <>
        constexpr PrivateField<&SurfaceDeformSubsystem::_rippleCount> kEnvironmentWatchField<struct RippleCount>{};
        template <>
        constexpr PrivateField<&SurfaceDeformGrid::_listTexel> kEnvironmentWatchField<struct DeformTexels>{};
        template <>
        constexpr PrivateField<&SurfaceDeformGrid::_ripple> kEnvironmentWatchField<struct RippleChannel>{};
        template <>
        constexpr PrivateField<&SurfaceDeformGrid::RippleField::_listHeight> kEnvironmentWatchField<struct RippleHeights>{};
        template <>
        constexpr PrivateField<&SurfaceDeformGrid::RippleField::_listPrevious> kEnvironmentWatchField<struct RipplePreviousHeights>{};
        template <>
        constexpr PrivateField<&SurfaceFootprintSubsystem::_placedCount> kEnvironmentWatchField<struct PlacedFootstepCount>{};
        template <>
        constexpr PrivateField<&SurfaceFootprintSubsystem::_wetPrintCount> kEnvironmentWatchField<struct WetPrintCount>{};
        template <>
        constexpr PrivateField<&SurfaceFootprintSubsystem::_sceneRecord> kEnvironmentWatchField<struct SceneFootstepRecord>{};
        template <>
        constexpr PrivateField<&SurfaceFootprintSubsystem::_mapObjectRecord> kEnvironmentWatchField<struct ObjectFootstepRecords>{};
        template <>
        constexpr PrivateField<&FoliageComponent::_listCell> kEnvironmentWatchField<struct FoliageCells>{};

        /** @brief 환경 계통(표면 발자국 · 변형 · 배 · 폴리지 · 바람)의 감시 값 · 개발 명령 · 캡처 대기입니다. */
        struct EnvironmentWatchesInternal
        {
            /** @brief 감시 값이 읽을 기록입니다 — @p bTarget 이면 대상 오브젝트의 기록, 아니면 씬 전체입니다. 없으면 @p outValue 에 까닭을 적고 nullptr 입니다. */
            static const SurfaceFootprintSubsystem::FootstepRecord* findRecord( const AutomationWatchQuery& query, bool bTarget, AutomationWatchValue& outValue )
            {
                const SurfaceFootprintSubsystem* pSystem = query.findSceneSubsystem<SurfaceFootprintSubsystem>();
                if ( pSystem == nullptr )
                    return nullptr;
                if ( bTarget == false )
                    return &kEnvironmentWatchField<SceneFootstepRecord>.read( *pSystem );
                const GameObject* pTarget = query.findTargetObject( outValue );
                if ( pTarget == nullptr )
                    return nullptr;
                const auto& mapRecord = kEnvironmentWatchField<ObjectFootstepRecords>.read( *pSystem );
                const auto  found     = mapRecord.find( pTarget->getObjectID() );
                if ( found != mapRecord.end() )
                    return &found->second;
                outValue.setText( "the target has not stepped yet" );
                return nullptr;
            }

            /** @brief 기록이 있고 마지막 발걸음이 있으면 그 기록입니다. 없으면 까닭을 적고 nullptr 입니다. */
            static const SurfaceFootprintSubsystem::FootstepRecord* findLastStep( const AutomationWatchQuery& query, bool bTarget, AutomationWatchValue& outValue )
            {
                const SurfaceFootprintSubsystem::FootstepRecord* pRecord = findRecord( query, bTarget, outValue );
                if ( pRecord != nullptr && pRecord->_lastType.empty() )
                {
                    outValue.setText( "no footstep yet" );
                    return nullptr;
                }
                return pRecord;
            }

            /** @brief 반응을 볼 종류의 기록입니다 — @p bByType 면 키의 종류, 아니면 마지막 발걸음. 없으면 까닭을 적고 nullptr 입니다. */
            static const SurfaceFootprintSubsystem::FootstepRecord::TypeStats* findNote( const AutomationWatchQuery& query, bool bTarget, bool bByType, AutomationWatchValue& outValue )
            {
                const SurfaceFootprintSubsystem::FootstepRecord* pRecord = bByType ? findRecord( query, bTarget, outValue ) : findLastStep( query, bTarget, outValue );
                if ( pRecord == nullptr )
                    return nullptr;
                const SurfaceFootprintSubsystem::FootstepRecord::TypeStats* pNote = bByType ? pRecord->findType( hashed_string( query._key ) ) : pRecord->findLast();
                if ( pNote == nullptr )
                    outValue.setText( "no footstep on that surface type yet" );
                return pNote;
            }

            /** @brief 종류 `key` 를 밟은 발걸음 수(누적)입니다. */
            template <bool bTarget>
            [[nodiscard]] static bool tryGetCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceFootprintSubsystem::FootstepRecord* pRecord = findRecord( query, bTarget, outValue );
                // 대상이 아직 걷지 않았으면 0 이다 — 조건 대기가 첫 걸음을 기다릴 수 있게.
                const bool bNotYet = bTarget && pRecord == nullptr && query.findTargetObject() != nullptr;
                if ( pRecord == nullptr && bNotYet == false )
                    return false;
                outValue.setNumber( pRecord != nullptr ? pRecord->getCount( hashed_string( query._key ) ) : 0u );
                return true;
            }

            /** @brief 마지막 발걸음의 표면 종류 이름입니다. */
            template <bool bTarget>
            [[nodiscard]] static bool tryGetLastType( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceFootprintSubsystem::FootstepRecord* pRecord = findLastStep( query, bTarget, outValue );
                if ( pRecord == nullptr )
                    return false;
                outValue.setText( pRecord->_lastType.c_str() );
                return true;
            }

            /** @brief 마지막 발걸음이 고른 반응("dry" · "wet")입니다. */
            template <bool bTarget>
            [[nodiscard]] static bool tryGetLastState( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceFootprintSubsystem::FootstepRecord::TypeStats* pNote = findNote( query, bTarget, false, outValue );
                if ( pNote == nullptr )
                    return false;
                outValue.setText( pNote->_bLastWet == SW_TRUE ? "wet" : "dry" );
                return true;
            }

            /** @brief 마지막 발걸음 반응의 글 칸 @p kField(소리 이벤트 · 효과 경로)입니다. 빈 칸은 "none" 입니다. */
            template <auto kField, bool bTarget, bool bByType = false>
            [[nodiscard]] static bool tryGetLastText( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceFootprintSubsystem::FootstepRecord::TypeStats* pNote = findNote( query, bTarget, bByType, outValue );
                if ( pNote == nullptr )
                    return false;
                const auto& text = pNote->*kField;
                outValue.setText( text.empty() ? "none" : text.c_str() );
                return true;
            }

            /** @brief 감시 값 `Surface.DeformDepth` 입니다. 키 "x z"(월드 m) 자리가 꺼진 깊이(m, 솟았으면 음수)입니다. */
            [[nodiscard]] static bool tryGetDepth( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceDeformSubsystem* pSystem = query.findSceneSubsystem<SurfaceDeformSubsystem>();
                float32                       arrPoint[2]{};
                if ( pSystem == nullptr || StringUtil::parseExactFloats( query._key, " ", arrPoint, 2 ) == false )
                {
                    outValue.setText( "key must be 'x z' (world meters)" );
                    return false;
                }
                outValue.setNumber( -pSystem->getHeightAt( arrPoint[0], arrPoint[1] ) );
                return true;
            }

            /** @brief 격자 @p grid 의 월드 (@p centerX, @p centerZ) 둘레 한 변 2 × @p halfSize 정사각형 안에서 가장 깊은 꺼짐(m, 0 이상)입니다. 창 밖 칸은 0 입니다. */
            static float32 computeMaxDepthNear( const SurfaceDeformGrid& grid, float32 centerX, float32 centerZ, float32 halfSize )
            {
                if ( grid.isReady() == false )
                    return 0.0f;
                const int32   resolution = static_cast<int32>( grid.getResolution() );
                const float32 texelSize  = grid.getExtent() / static_cast<float32>( resolution );
                const float2  origin     = grid.getOrigin();
                const int32   minX       = MathUtil::floorToIntClamped( ( centerX - halfSize - origin._x ) / texelSize, 0, resolution );
                const int32   minZ       = MathUtil::floorToIntClamped( ( centerZ - halfSize - origin._y ) / texelSize, 0, resolution );
                const int32   maxX       = MathUtil::floorToIntClamped( ( centerX + halfSize - origin._x ) / texelSize + 1.0f, 0, resolution );
                const int32   maxZ       = MathUtil::floorToIntClamped( ( centerZ + halfSize - origin._y ) / texelSize + 1.0f, 0, resolution );
                float32       deepest    = 0.0f;
                for ( int32 z = minZ; z < maxZ; ++z )
                {
                    for ( int32 x = minX; x < maxX; ++x )
                    {
                        deepest = MathUtil::max( deepest, -kEnvironmentWatchField<DeformTexels>.read( grid )[static_cast<size_t>( z ) * resolution + x]._height );
                    }
                }
                return deepest;
            }

            /** @brief 감시 값 `Surface.DeformDeepestNear` 입니다. 키 "x z r"(월드 m) — (x, z) 둘레 한 변 2r 정사각형 안에서 가장 깊이 꺼진 깊이(m)입니다. */
            [[nodiscard]] static bool tryGetDeepestNear( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceDeformSubsystem* pSystem = query.findSceneSubsystem<SurfaceDeformSubsystem>();
                float32                       arrArea[3]{};
                const bool                    bAreaRead = pSystem != nullptr && StringUtil::parseExactFloats( query._key, " ", arrArea, 3 );
                if ( bAreaRead == false || arrArea[2] < 0.0f )
                {
                    outValue.setText( "key must be 'x z r' (world meters, r >= 0)" );
                    return false;
                }
                outValue.setNumber( computeMaxDepthNear( kEnvironmentWatchField<DeformGrid>.read( *pSystem ), arrArea[0], arrArea[1], arrArea[2] ) );
                return true;
            }

            /** @brief 감시 값 `Surface.DeformWetTexels` 입니다. 젖은 자국이 아직 마르지 않은 칸 수입니다. */
            [[nodiscard]] static bool tryGetWetTexels( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceDeformSubsystem* pSystem = query.findSceneSubsystem<SurfaceDeformSubsystem>();
                if ( pSystem == nullptr )
                    return false;
                uint32 wetCount = 0;
                for ( const SurfaceDeformGrid::Texel& texel : kEnvironmentWatchField<DeformTexels>.read( kEnvironmentWatchField<DeformGrid>.read( *pSystem ) ) )
                {
                    wetCount += texel._wet > 0.0f ? 1u : 0u;
                }
                outValue.setNumber( wetCount );
                return true;
            }

            /** @brief 감시 값 `Surface.RippleTexels` 입니다. 수면의 물결이 아직 잦아들지 않은 칸 수입니다(0 이면 잔잔한 수면). */
            [[nodiscard]] static bool tryGetRippleTexels( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceDeformSubsystem* pSystem = query.findSceneSubsystem<SurfaceDeformSubsystem>();
                if ( pSystem == nullptr )
                    return false;
                // 이번 걸음과 지난 걸음의 높이 가운데 하나라도 0 이 아니면 아직 퍼지는 칸이다. 누른 적이 없으면 두 벌 모두 비어 있다.
                const auto&            ripple       = kEnvironmentWatchField<RippleChannel>.read( kEnvironmentWatchField<DeformGrid>.read( *pSystem ) );
                const vector<float32>& listHeight   = kEnvironmentWatchField<RippleHeights>.read( ripple );
                const vector<float32>& listPrevious = kEnvironmentWatchField<RipplePreviousHeights>.read( ripple );
                uint32                 activeCount  = 0;
                for ( size_t cell = 0; cell < listHeight.size(); ++cell )
                {
                    activeCount += listHeight[cell] != 0.0f || listPrevious[cell] != 0.0f ? 1u : 0u;
                }
                outValue.setNumber( activeCount );
                return true;
            }

            // 값 하나를 읽는 배 감시 값(속도 · 돛 힘 · 기울기 최댓값)은 `BoatComponent` 의 `FUNCTION( Watch )` 다. 수 또는 글을 내는 회전 반경만 여기 있다.
            /** @brief 감시 값 `Boat.TurnRadius` 입니다. 선수 방향 속도 / 위 축 회전 속도(m)이고, 거의 돌지 않으면 글 `straight` 입니다. */
            [[nodiscard]] static bool tryGetTurnRadius( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const BoatComponent* pBoat = query.findTargetComponent<BoatComponent>( outValue );
                if ( pBoat == nullptr )
                    return false;
                const BoatComponent::State& state = pBoat->getState();
                if ( MathUtil::abs( state._yawRate ) < MathUtil::kCoarseEpsilon )
                    outValue.setText( "straight" );
                else
                    outValue.setNumber( MathUtil::abs( state._forwardSpeed / state._yawRate ) );
                return true;
            }

            /** @brief 감시 값 `Foliage.InfluencerCount` 입니다. 씬의 켜진 풀 휘게 하는 구 수입니다(셰이더는 카메라에 가까운 넷을 싣는다). */
            [[nodiscard]] static bool tryGetInfluencerCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint32 count = 0;
                for ( const FoliageInfluencerComponent* pInfluencer : pManager->getComponentRegistry().getAll<FoliageInfluencerComponent>() )
                {
                    if ( pInfluencer->isActiveInHierarchy() && pInfluencer->getRadius() > 0.0f )
                        ++count;
                }
                outValue = static_cast<float64>( count );
                return true;
            }

            /** @brief 감시 값 `Terrain.WrittenEditCount` — 디스크에서 다시 읽은 뒤 높이나 스플랫을 쓴 지형 수입니다(저장하지 않은 편집이 교체 · 리로드를 넘었는지 본다). */
            [[nodiscard]] static bool tryGetTerrainWrittenEditCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint32 count{ 0 };
                for ( const TerrainComponent* pTerrain : pManager->getComponentRegistry().getAll<TerrainComponent>() )
                {
                    if ( pTerrain->hasWrittenEdits() )
                        ++count;
                }
                outValue = static_cast<float64>( count );
                return true;
            }

            /** @brief 감시 값 `Wind.Speed` 입니다. 씬의 바람 풍속(m/s, 적은 풍속 × 날씨 배율)입니다. */
            [[nodiscard]] static bool tryGetSpeed( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                WindSettings wind;
                if ( query._pManager == nullptr || WindComponent::tryGetWind( *query._pManager, wind ) == false )
                {
                    outValue.setText( "no wind in the scene" );
                    return false;
                }
                outValue.setNumber( wind._speed );
                return true;
            }

            /** @brief 감시 값 `Surface.GroundType` 입니다. 대상의 `GroundSurfaceComponent` 가 마지막으로 읽은 표면 종류입니다(디딘 것이 없으면 값이 없다). */
            [[nodiscard]] static bool tryGetGroundType( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GroundSurfaceComponent* pGround = query.findTargetComponent<GroundSurfaceComponent>( outValue );
                if ( pGround == nullptr )
                    return false;
                if ( pGround->getGroundType().empty() )
                {
                    outValue.setText( "no ground under the target" );
                    return false;
                }
                outValue.setText( pGround->getGroundType().c_str() );
                return true;
            }

            /** @brief `surface.probe <object> [length]` — 오브젝트 발 아래의 표면(종류 · 형식 · 재질 · 지형 레이어 · 법선 · 표면 속도 · 물 깊이 · 젖음 · 이동 계수)을 적습니다. */
            static DevCommandResult runProbe( const vector<string>& listArgument )
            {
                float32    length  = 1.0f;
                const bool bParsed = listArgument.size() == 1 || DevCommandRegistrySubsystem::readPositiveFloatArgument( listArgument[1], length );
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::makeFormat( "surface.probe: %#", found.error() );
                const SharedAssetRef<SurfaceTypeCatalog> table = SurfaceTypeCatalog::findDefault(); // 표본이 이 표 안을 가리키므로 응답을 쓸 때까지 쥔다
                SurfaceSample                            sample;
                if ( table == nullptr || GroundSurfaceComponent::trySampleUnder( **found, length, *table, sample ) == false )
                    return DevCommandFailure::makeFormat( "surface.probe: nothing with a surface type under '%#' (see Surface.TypeMissing in the log)", listArgument[0] );
                return DevCommandReply::okFormat( "surface %# type=%# source=%# material=%# layer=%# point=%#,%#,%# normal=%#,%#,%# velocity=%#,%#,%# water=%# wetness=%# moveScale=%#", listArgument[0],
                                                  sample._pType->_name.c_str(), EnumNameCache::getEnumName( sample._source ), sample._material.c_str(),
                                                  sample._terrainLayer == SurfaceSample::kNoTerrainLayer ? int32{ constant::InvalidIndex::kInt32 } : static_cast<int32>( sample._terrainLayer ), sample._point._x, sample._point._y,
                                                  sample._point._z, sample._normal._x, sample._normal._y, sample._normal._z, sample._surfaceVelocity._x, sample._surfaceVelocity._y,
                                                  sample._surfaceVelocity._z, sample._waterDepth, sample._wetness, sample._pType->_moveScale );
            }

            /** @brief `surface.ripple <x> <z> <depth> <radius>` — 활성 씬의 수면 (x, z) 를 깊이 · 반지름(m)만큼 눌러 물결을 냅니다(반응 줄의 `_ripple` 과 같은 길 — 값을 맞춰 볼 때와 시나리오가 쓴다). */
            static DevCommandResult runRipple( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 4 )
                    return DevCommandFailure::invalidArguments();
                float3           point{};
                SurfaceRippleDef ripple;
                const bool       bPlaceRead = DevCommandRegistrySubsystem::readFloatArgument( listArgument[0], -MathUtil::kMaxFloat, MathUtil::kMaxFloat, point._x ) &&
                                              DevCommandRegistrySubsystem::readFloatArgument( listArgument[1], -MathUtil::kMaxFloat, MathUtil::kMaxFloat, point._z );
                const bool       bShapeRead = DevCommandRegistrySubsystem::readPositiveFloatArgument( listArgument[2], ripple._depth ) &&
                                              DevCommandRegistrySubsystem::readPositiveFloatArgument( listArgument[3], ripple._radius );
                if ( bPlaceRead == false || bShapeRead == false )
                    return DevCommandFailure::invalidArguments();
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                SurfaceDeformSubsystem& deform = pManager->getSubsystem<SurfaceDeformSubsystem>();
                const uint32            before = kEnvironmentWatchField<RippleCount>.read( deform );
                deform.applyRipple( ripple, point );
                if ( kEnvironmentWatchField<RippleCount>.read( deform ) == before )
                    return DevCommandFailure::make( "surface.ripple: no texel was pressed (outside the deform window, a dedicated server, or ripples are off in the surface type table)" );
                return DevCommandReply::okFormat( "surface.ripple %# %# depth=%# radius=%#", point._x, point._z, ripple._depth, ripple._radius );
            }

            /**
             * @brief 활성 씬의 폴리지가 지형 편집을 아직 따라가지 못했으면 진행 중(따라가는 폴리지 수)입니다 - 편집 뒤 가라앉는 시간과 다시 계산 사이에 찍힌 사진은 편집 전 배치를 담는다.
             *        시나리오가 고정 대기로 그 시간을 넉넉히 흘려 숨기던 것을 캡처 쪽이 기다린다(flow_terrain 의 지형 편집 뒤 나무 한 그루가 남았다).
             */
            static AutomationReadiness getFoliageFollowingTerrainReadiness()
            {
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                uint64                   behind   = 0;
                if ( pManager != nullptr )
                {
                    for ( const FoliageComponent* pFoliage : pManager->getComponentRegistry().getAll<FoliageComponent>() )
                    {
                        behind += pFoliage->isBehindTerrainEdits() ? 1u : 0u;
                    }
                }
                return behind > 0 ? AutomationReadiness::waiting( behind, "foliage still follows a terrain edit" ) : AutomationReadiness::ready();
            }

            /** @brief 배치 하나가 그리는 삼각형 수입니다(그릴 구간, 없으면 메시 LOD 0 전체 × 보이는 항목). 메시나 구간이 없으면 0 입니다. */
            static uint64 countBatchTriangles( const MeshInstanceBatch& batch, uint32 entryCount )
            {
                const Mesh* pMesh = batch.getRawMesh();
                if ( pMesh == nullptr || batch.isVisible() == false )
                    return 0;
                uint32 indexCount = pMesh->getIndexCount();
                if ( batch.getDrawSection().empty() == false )
                {
                    const optional<uint32> sectionIndex = pMesh->findSectionIndex( batch.getDrawSection() );
                    indexCount                          = sectionIndex.has_value() ? pMesh->getSections()[*sectionIndex]._indexCount : 0u;
                }
                uint64 visibleEntryCount = 0;
                for ( uint32 entry = 0; entry < entryCount; ++entry )
                {
                    visibleEntryCount += batch.isEntryVisible( entry ) ? 1u : 0u;
                }
                return static_cast<uint64>( indexCount / 3u ) * visibleEntryCount;
            }

            /** @brief 폴리지 하나의 보이는 배치가 그리는 삼각형 수의 합입니다(LOD 0 · GPU 컬링 전). 임포스터는 항목마다 둘이다. */
            static uint64 countVisibleTriangles( const FoliageComponent& foliage )
            {
                uint64 count = 0;
                for ( const auto& cell : kEnvironmentWatchField<FoliageCells>.read( foliage ) )
                {
                    for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
                    {
                        count += countBatchTriangles( *pBatch, cell._instanceCount );
                    }
                }
                return count;
            }

            /** @brief 폴리지 하나에서 지금 임포스터로 그리는 셀 수입니다(셀 거리가 레이어의 `_impostorStart` 를 넘은 셀). */
            static uint64 countVisibleImpostorBatches( const FoliageComponent& foliage )
            {
                uint64 count = 0;
                for ( const auto& cell : kEnvironmentWatchField<FoliageCells>.read( foliage ) )
                {
                    count += cell._bHasImpostor == SW_TRUE && cell._listBatch.back()->isVisible() ? 1u : 0u;
                }
                return count;
            }

            /** @brief 씬의 켜진 폴리지마다 @p kCount 로 센 값의 합입니다(임포스터 켬 · 끔 두 숲을 오브젝트 켜기로 바꿔 견주는 시나리오가 읽는다). */
            template <uint64 ( *kCount )( const FoliageComponent& )>
            [[nodiscard]] static bool sumActive( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint64 sum = 0;
                for ( const FoliageComponent* pFoliage : pManager->getComponentRegistry().getAll<FoliageComponent>() )
                {
                    if ( pFoliage->isActiveInHierarchy() )
                        sum += kCount( *pFoliage );
                }
                outValue = static_cast<float64>( sum );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( surfaceFootprintPlaced, "Surface.FootprintPlaced", "Footprints stamped on the surface deform layer in this scene (cumulative)",
                         &AutomationWatchUtil::tryGetSceneSubsystemField<&kEnvironmentWatchField<PlacedFootstepCount>>, Simulation );
    SW_AUTOMATION_WATCH( surfaceWetPrintPlaced, "Surface.WetPrintPlaced", "Wet prints left by wet feet on dry ground in this scene (cumulative)",
                         &AutomationWatchUtil::tryGetSceneSubsystemField<&kEnvironmentWatchField<WetPrintCount>>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceFootstepCount, "Surface.FootstepCount", "Footsteps on the surface type named key (cumulative)", &EnvironmentWatchesInternal::tryGetCount<false>,
                               false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceLastFootstep, "Surface.LastFootstep", "Surface type of the last footstep", &EnvironmentWatchesInternal::tryGetLastType<false>, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceObjectFootstepCount, "Surface.ObjectFootstepCount", "Footsteps of the target object on the surface type named key (cumulative; 0 before its first step)",
                               &EnvironmentWatchesInternal::tryGetCount<true>, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceObjectLastFootstep, "Surface.ObjectLastFootstep", "Surface type of the target object's last footstep", &EnvironmentWatchesInternal::tryGetLastType<true>,
                               true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceObjectLastFootstepState, "Surface.ObjectLastFootstepState", "Response the target object's last footstep took: dry or wet",
                               &EnvironmentWatchesInternal::tryGetLastState<true>, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceObjectLastFootstepSound, "Surface.ObjectLastFootstepSound", "Audio event of the target object's last footstep response (none: silent)",
                               (&EnvironmentWatchesInternal::tryGetLastText<&SurfaceFootprintSubsystem::FootstepRecord::TypeStats::_lastSound, true>), true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceObjectLastFootstepEffect, "Surface.ObjectLastFootstepEffect", "Effect of the target object's last footstep response (none: no effect)",
                               (&EnvironmentWatchesInternal::tryGetLastText<&SurfaceFootprintSubsystem::FootstepRecord::TypeStats::_lastEffect, true>), true, false, Simulation );
    // 종류마다: 두 발이 한 프레임에 다른 종류를 디디면 "마지막 발걸음" 은 나중 것 하나다 — 그 종류를 마지막으로 밟은 반응을 키로 본다.
    SW_AUTOMATION_QUERY_WATCH( surfaceObjectFootstepSoundOn, "Surface.ObjectFootstepSoundOn", "Audio event of the target object's last footstep on the surface type named key (none: silent)",
                               (&EnvironmentWatchesInternal::tryGetLastText<&SurfaceFootprintSubsystem::FootstepRecord::TypeStats::_lastSound, true, true>), true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceObjectFootstepEffectOn, "Surface.ObjectFootstepEffectOn", "Effect of the target object's last footstep on the surface type named key (none: no effect)",
                               (&EnvironmentWatchesInternal::tryGetLastText<&SurfaceFootprintSubsystem::FootstepRecord::TypeStats::_lastEffect, true, true>), true, true, Simulation );

    // 표면 변형 층의 값은 씬 틱(`SurfaceDeformSubsystem::update` · `stamp` · `applyRipple`)이 게임 걸음마다 CPU 격자에 쓴다. 텍스처는 그 격자를 보낸 사본이라 그리지 않아도 값이 바뀐다 — `Simulation` 이다.
    SW_AUTOMATION_QUERY_WATCH( surfaceDeformDepth, "Surface.DeformDepth", "Depth (m) the surface deform layer sank at key 'x z' (negative: raised)", &EnvironmentWatchesInternal::tryGetDepth, false,
                               true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceDeformDeepestNear, "Surface.DeformDeepestNear", "Deepest sink (m) within the square of half side r around key 'x z r'",
                               &EnvironmentWatchesInternal::tryGetDeepestNear, false, true, Simulation );
    SW_AUTOMATION_WATCH( surfaceDeformStamps, "Surface.DeformStamps", "Stamps put on the surface deform layer in this scene (cumulative)", &AutomationWatchUtil::tryGetSceneSubsystemValue<&SurfaceDeformSubsystem::getStampCount>, Simulation );
    SW_AUTOMATION_WATCH( surfaceDeformHeld, "Surface.DeformHeld", "Stamps held on the surface deform layer now", &AutomationWatchUtil::tryGetSceneSubsystemValue<&SurfaceDeformSubsystem::getPersistentStampCount>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceDeformWetTexels, "Surface.DeformWetTexels", "Texels of the surface deform layer still wet from wet footprints", &EnvironmentWatchesInternal::tryGetWetTexels,
                               false, false, Simulation );
    SW_AUTOMATION_WATCH( surfaceRipples, "Surface.Ripples", "Ripples raised on the water channel of the surface deform layer in this scene (cumulative)",
                         &AutomationWatchUtil::tryGetSceneSubsystemField<&kEnvironmentWatchField<RippleCount>>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceRippleTexels, "Surface.RippleTexels", "Texels of the surface deform layer whose water ripples have not died down yet (0: calm water)",
                               &EnvironmentWatchesInternal::tryGetRippleTexels, false, false, Simulation );

    SW_AUTOMATION_QUERY_WATCH( boatTurnRadius, "Boat.TurnRadius", "Turning radius (m) of the boat on target: forward speed / yaw rate (text straight when not turning)",
                               &EnvironmentWatchesInternal::tryGetTurnRadius, true, false, Simulation );

    SW_AUTOMATION_WATCH( foliageInfluencerCount, "Foliage.InfluencerCount", "Active foliage influencer spheres in the scene (grass bends around them)", &EnvironmentWatchesInternal::tryGetInfluencerCount, Simulation );

    SW_AUTOMATION_WATCH( terrainWrittenEditCount, "Terrain.WrittenEditCount", "Terrains whose heights or splat were written since they were last read from disk",
                         &EnvironmentWatchesInternal::tryGetTerrainWrittenEditCount, Simulation );

    SW_AUTOMATION_QUERY_WATCH( windSpeed, "Wind.Speed", "Wind speed of the scene (m/s, authored speed x weather scale, without gusts)", &EnvironmentWatchesInternal::tryGetSpeed, false, false, Simulation );

    SW_AUTOMATION_QUERY_WATCH( surfaceGroundType, "Surface.GroundType", "Surface type the target's GroundSurfaceComponent stood on last", &EnvironmentWatchesInternal::tryGetGroundType, true, false, Simulation );
    SW_DEV_COMMAND( SurfaceProbe, "surface.probe", "surface.probe <object> [length]",
                    "Print the surface under an object's feet: type, source (collider, terrain layer, water), material, normal, surface velocity, water depth, wetness, move scale",
                    &EnvironmentWatchesInternal::runProbe );
    SW_DEV_COMMAND( SurfaceRipple, "surface.ripple", "surface.ripple <x> <z> <depth> <radius>",
                    "Press the water surface at world x z down by depth within radius (meters); the dent spreads as rings on the water channel of the surface deform layer",
                    &EnvironmentWatchesInternal::runRipple );

    SW_STATIC_REGISTRATION( AutomationBlocker, foliageFollowingTerrain, "FoliageFollowingTerrain", &EnvironmentWatchesInternal::getFoliageFollowingTerrainReadiness, AutomationBlockScope::Capture );

    SW_AUTOMATION_WATCH( foliageVisibleTriangles, "Foliage.VisibleTriangles", "Triangles the visible foliage batches of every active foliage component draw (LOD 0, before GPU culling)",
                         &EnvironmentWatchesInternal::sumActive<&EnvironmentWatchesInternal::countVisibleTriangles>, DrawnFrame );
    SW_AUTOMATION_WATCH( foliageImpostorBatches, "Foliage.ImpostorBatches", "Foliage cells of every active foliage component drawn as octahedral impostors now", &EnvironmentWatchesInternal::sumActive<&EnvironmentWatchesInternal::countVisibleImpostorBatches>, DrawnFrame );
} // namespace sw
