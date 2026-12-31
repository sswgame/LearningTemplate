#include "pch.h"

#include "Dev/Game/World/Spline/SplineRoadBuilder.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"
#include "Dev/Tools/World/Interface/TerrainHeightLayerStack.h"

#include "Engine/Data/Curve/SplinePath.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplineRoadComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/TypeInfo.h"

// 개발 구성에만 있다(GameFrameworkDev 모듈, 매니페스트가 배포에서 끈다). 배포의 길은 쿠킹이 구운 메시만 읽는다.
namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSplineRoadBuilderField{};
        template <>
        constexpr PrivateField<&SplineRoadComponent::_previewState> kSplineRoadBuilderField<struct Preview>{};
        template <>
        constexpr PrivateField<&SplineRoadComponent::_terrainFalloff> kSplineRoadBuilderField<struct TerrainFalloff>{};

        struct SplineRoadBuilderInternal
        {
            static constexpr float32 kMinLength         = MathUtil::kLooseEpsilon;
            static constexpr uint32  kProfilePointCount = SplineRoadBuilder::kProfilePointCount;
            /** @brief 머티리얼 슬롯의 메시 구간 이름입니다. */
            static constexpr const utf8* kArrSlotName[SplineRoadShape::kMaxMaterialSlotCount] = { "slot0", "slot1", "slot2", "slot3", "slot4", "slot5", "slot6", "slot7" };
            /** @brief 쿠킹이 더하는 충돌 컴포넌트의 이름입니다(오브젝트 안의 컴포넌트 키). */
            static constexpr const utf8* kCollisionComponentName = "SplineRoadCollision";

            /** @brief 길 시작점을 덮는 지형입니다. 없으면 nullptr 입니다. */
            static TerrainComponent* findRoadTerrain( const SplineRoadComponent& road )
            {
                const SplineComponent* const   pSpline  = road.getOwner().getComponent<SplineComponent>();
                const GameObjectManager* const pManager = road.findManager();
                const bool                     bHasPath = pSpline != nullptr && pManager != nullptr && pSpline->getWorldPath().isValid();
                if ( bHasPath == false )
                    return nullptr;
                const SplinePath::Sample start = pSpline->getWorldPath().sampleAtDistance( 0.0f );
                return TerrainComponent::findTerrainAt( *pManager, start._position._x, start._position._z );
            }

            /** @brief 단면 꺾은선의 점(옆 비킴, 높이)입니다. 왼쪽 경계석 바깥 아래에서 오른쪽 경계석 바깥 아래까지 간다. */
            static void makeProfile( const SplineRoadProfile& profile, float2 ( &outArrPoint )[kProfilePointCount] )
            {
                const float32 half                         = profile._width * 0.5f;
                const float32 shoulder                     = half + profile._shoulderWidth;
                const float32 outer                        = shoulder + profile._borderWidth;
                const float32 height                       = profile._borderHeight;
                const float2  arrPoint[kProfilePointCount] = {
                    {   -outer,   0.0f},
                    {   -outer, height},
                    {-shoulder, height},
                    {-shoulder,   0.0f},
                    {    -half,   0.0f},
                    {     half,   0.0f},
                    { shoulder,   0.0f},
                    { shoulder, height},
                    {    outer, height},
                    {    outer,   0.0f}
                };
                for ( uint32 index = 0; index < kProfilePointCount; ++index )
                {
                    outArrPoint[index] = arrPoint[index];
                }
            }

            /** @brief 길 하나의 메시 @p road 를 @p inoutBaked 뒤에 붙입니다. 구간은 길 전체(@p sectionName)와 슬롯마다(`<이름>_slot<k>`)입니다. */
            static void appendRoad( const MeshAssetData& road, const hashed_string& sectionName, MeshAssetData& inoutBaked )
            {
                const uint32 vertexBase = static_cast<uint32>( inoutBaked._listVertex.size() );
                const uint32 indexBase  = static_cast<uint32>( inoutBaked._listIndex.size() );
                inoutBaked._listVertex.insert( inoutBaked._listVertex.end(), road._listVertex.begin(), road._listVertex.end() );
                for ( const uint32 index : road._listIndex )
                {
                    inoutBaked._listIndex.push_back( vertexBase + index );
                }
                MeshSection whole;
                whole._name       = sectionName;
                whole._firstIndex = indexBase;
                whole._indexCount = static_cast<uint32>( road._listIndex.size() );
                inoutBaked._listSection.push_back( whole );
                for ( const MeshSection& slot : road._listSection )
                {
                    StringBuilder<constant::buffer::kMax128> name;
                    name.appendFormat( "%#_%#", sectionName.view(), slot._name.view() );
                    MeshSection section = slot;
                    section._name       = hashed_string( name.view() );
                    section._firstIndex = indexBase + slot._firstIndex;
                    inoutBaked._listSection.push_back( section );
                }
            }

            /** @brief 비율 @p fraction 이 구간 @p section 안이면 true 입니다(끝을 넘어 감긴 구간을 허용합니다). */
            static bool isInSection( const SplineRoadSection& section, float32 fraction )
            {
                if ( section._to - section._from >= 1.0f )
                    return true;
                if ( section._from <= section._to )
                    return section._from <= fraction && fraction <= section._to;
                return fraction >= section._from || fraction <= section._to; // 끝을 넘어 감긴 구간
            }

            /** @brief 뱅크 조절점이 비율 오름차순이면 true 입니다. 메시 짓기 · 깎기가 어긋난 순서를 거절한다(조용히 정렬하지 않는다). */
            static bool hasOrderedBankPoints( const SplineRoadShape& shape )
            {
                for ( size_t index = 1; index < shape._listBankPoint.size(); ++index )
                {
                    if ( shape._listBankPoint[index]._at < shape._listBankPoint[index - 1]._at )
                        return false;
                }
                return true;
            }

            /**
             * @brief 쿠킹 변환의 오브젝트 고치기입니다. 길 컴포넌트에 구운 메시 @p outputID 와 구간을 적습니다.
             * @details 메시 컴포넌트의 메시는 적지 않는다 — 쿠킹이 상태를 되읽을 때 아직 없는 파일을 읽게 된다. 길이 시작할 때 건다(`SplineRoadComponent::onBeginPlay`).
             * @return 길이 없으면 `Unchanged`, 스플라인이 없거나 칸을 쓰지 못하면 오류를 남기고 `Failed` 입니다.
             */
            static ChangeResult bakeObject( GameObject& object, uint64 key, string_view outputID )
            {
                SplineRoadComponent* const pRoad = object.getComponent<SplineRoadComponent>();
                if ( pRoad == nullptr )
                    return ChangeResult::Unchanged;
                const SplineComponent* const pSpline  = object.getComponent<SplineComponent>();
                const hashed_string          section  = SplineRoadBuilder::makeBakedSectionName( key );
                const bool                   bWritten = pSpline != nullptr && PropertySerializer::applyPropertyText( *pRoad, hashed_string( "_bakedMesh" ), outputID ) && PropertySerializer::applyPropertyText( *pRoad, hashed_string( "_bakedSection" ), section.view() );
                if ( bWritten == false )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.RoadNotTransformed", "Spline road cook: the road on '%#' has no SplineComponent or its baked fields could not be written", object.getName().c_str() );
                    return ChangeResult::Failed;
                }
                return ChangeResult::Changed;
            }

            /**
             * @brief 길 충돌 쿠킹 변환의 오브젝트 고치기입니다. 길이 있는 오브젝트의 스플라인에 충돌 에셋 @p outputID 의 이 길 구간을 쓰는 정적 삼각 메시 충돌(`SplineRoadCollision`)을 붙입니다.
             * @return 길이 없으면 `Unchanged`, 스플라인이 없거나 붙이지 못하면 오류를 남기고 `Failed` 입니다.
             */
            static ChangeResult bakeCollisionObject( GameObject& object, uint64 key, string_view outputID )
            {
                using Internal = SplineRoadBuilderInternal;
                if ( object.getComponent<SplineRoadComponent>() == nullptr )
                    return ChangeResult::Unchanged;

                // 길 메시는 스플라인 로컬이라 스플라인에 그대로(로컬 0) 붙인다.
                // 변환을 다시 걸면(같은 오브젝트를 두 번 굽기) 앞서 더한 충돌을 고쳐 쓴다. 다른 강체가 이미 있으면 한 오브젝트에 바디가 둘이 되어 거절한다.
                RigidBodyComponent* pBody      = nullptr;
                bool                bOtherBody = false;
                object.forEachComponentOfType<RigidBodyComponent>( [&pBody, &bOtherBody]( RigidBodyComponent* pExisting )
                {
                    if ( pExisting->getComponentName() == hashed_string( Internal::kCollisionComponentName ) )
                        pBody = pExisting;
                    else
                        bOtherBody = true;
                } );
                if ( bOtherBody )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.CollisionBodyExists", "Spline road cook: '%#' already has a RigidBodyComponent - the road collision would be a second body on the object", object.getName().c_str() );
                    return ChangeResult::Failed;
                }
                if ( pBody == nullptr )
                    pBody = object.addComponent<RigidBodyComponent>();
                if ( pBody == nullptr )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.CollisionNotAdded", "Spline road cook: the road collision could not be added to '%#'", object.getName().c_str() );
                    return ChangeResult::Failed;
                }
                pBody->setComponentName( hashed_string( Internal::kCollisionComponentName ) );
                pBody->setBodyType( PhysicsBodyType::Static );
                PhysicsShapeDesc3D shape;
                shape._type          = PhysicsShapeType3D::TriangleMesh;
                shape._meshCollision = AssetRef<MeshCollisionAsset>( outputID );
                shape._meshSection   = SplineRoadBuilder::makeBakedSectionName( key );
                pBody->setShapes( { shape } );
                SplineComponent* const pSpline = object.getComponent<SplineComponent>();
                if ( pSpline == nullptr || pBody->attachToComponent( pSpline, AttachRule::KeepRelative ) == false )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.CollisionNotAttached", "Spline road cook: the road collision of '%#' could not be attached to its spline", object.getName().c_str() );
                    return ChangeResult::Failed;
                }
                return ChangeResult::Changed;
            }

            /**
             * @brief 쿠킹본 하나의 길을 모두 지어 @p outBaked 하나로 잇습니다. 메시와 충돌의 곁 출력이 함께 부릅니다(같은 메시에서 나와 구간이 어긋나지 않는다).
             * @return 길이 있으면 `Written`(파일은 부른 쪽이 쓴다), 없으면 `Skipped`, 지을 수 없는 길이 있으면 오류를 남기고 `Failed` 입니다.
             */
            static CookOutputResult buildBakedRoads( const vector<SceneCookObject>& listObject, const AbsolutePath& outputPath, MeshAssetData& outBaked )
            {
                using Internal = SplineRoadBuilderInternal;
                outBaked       = MeshAssetData{};
                for ( const SceneCookObject& object : listObject )
                {
                    const SplineRoadComponent* const pRoad   = object._pObject->getComponent<SplineRoadComponent>();
                    const SplineComponent* const     pSpline = object._pObject->getComponent<SplineComponent>();
                    MeshAssetData                    road{};
                    if ( pRoad == nullptr )
                        continue;
                    if ( pSpline == nullptr || SplineRoadBuilder::buildMesh( pSpline->getLocalPath(), pRoad->getShape(), road ) == false )
                    {
                        SW_LOG_ERROR_ID( "SplineRoadBuilder.RoadNotBaked", "Spline road cook: '%#' for '%#' has no SplineComponent or an unusable shape - not baked", object._pObject->getName().c_str(),
                                         outputPath.str() );
                        return CookOutputResult::Failed;
                    }
                    Internal::appendRoad( road, SplineRoadBuilder::makeBakedSectionName( object._key ), outBaked );
                }
                return outBaked._listSection.empty() ? CookOutputResult::Skipped : CookOutputResult::Written;
            }

            /** @brief 쿠킹 변환의 곁 출력입니다. 쿠킹본의 길 전부를 메시 하나에 씁니다. 길이 없으면 건너뜁니다. */
            static CookOutputResult writeBakedMesh( const vector<SceneCookObject>& listObject, const AbsolutePath& outputPath )
            {
                MeshAssetData          baked{};
                const CookOutputResult built = buildBakedRoads( listObject, outputPath, baked );
                if ( built != CookOutputResult::Written )
                    return built;
                if ( MeshAssetFormat::saveToFile( outputPath, baked ) == false )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.MeshNotWritten", "Spline road cook failed to write '%#'", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                SW_LOG_INFO_ID( "SplineRoadBuilder.Baked", "Cooked spline roads '%#' (%# sections, %# triangles)", outputPath.str(), static_cast<uint32>( baked._listSection.size() ),
                                static_cast<uint32>( baked._listIndex.size() / 3 ) );
                return CookOutputResult::Written;
            }

            /** @brief 길 충돌 쿠킹 변환의 곁 출력입니다. 구운 길 메시의 정점을 미리 합쳐 충돌 에셋 하나에 씁니다(첫 바디가 메시를 읽고 합치지 않는다). 길이 없으면 건너뜁니다. */
            static CookOutputResult writeBakedCollision( const vector<SceneCookObject>& listObject, const AbsolutePath& outputPath )
            {
                MeshAssetData          baked{};
                const CookOutputResult built = buildBakedRoads( listObject, outputPath, baked );
                if ( built != CookOutputResult::Written )
                    return built;
                if ( MeshCollisionAsset::makeFromMesh( baked ).saveToFile( outputPath ) == false )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.CollisionNotWritten", "길 쿠킹이 충돌 에셋 '%#' 을 쓰지 못했다", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                return CookOutputResult::Written;
            }

            /**
             * @brief 지형 깎기 쿠킹 변환의 오브젝트 고치기입니다. 깎는 길이면 그 길이 덮는 지형의 높이장 참조를 깎은 높이장 @p outputID 로 바꿉니다(지형은 다른 오브젝트다).
             * @details 쿠킹본의 길은 구운 메시를 읽어 미리보기를 부르지 않으므로 다시 깎지 않는다. 지형은 쿠킹본에서 깎은 높이를 그대로 읽는다(레이어 스택이 없다).
             *          쿠킹의 검증 짓기는 이 참조를 쿠킹 폴더에서 읽는다(`CookSession` 이 덮는 층). 그래서 곁 출력 작업이 씬 작업보다 먼저 돈다.
             * @return 깎는 길이 아니거나 덮는 지형이 없거나 이미 바꿨으면 `Unchanged`, 칸을 쓰지 못하면 오류를 남기고 `Failed` 입니다.
             */
            static ChangeResult bakeTerrainObject( GameObject& object, uint64, string_view outputID )
            {
                using Internal = SplineRoadBuilderInternal;
                // 길 쪽에서 덮는 지형을 고친다. 곁 출력도 같은 대상 오브젝트의 길만 모으므로 두 함수가 같은 길을 본다.
                const SplineRoadComponent* const pRoad    = object.getComponent<SplineRoadComponent>();
                TerrainComponent* const          pTerrain = pRoad != nullptr && ReflectedFieldRead::read<bool>( *pRoad, "_bFlattenTerrain" ) ? Internal::findRoadTerrain( *pRoad ) : nullptr;
                if ( pTerrain == nullptr || pTerrain->getHeightfieldPath() == outputID )
                    return ChangeResult::Unchanged;
                if ( PropertySerializer::applyPropertyText( *pTerrain, hashed_string( "_heightfieldPath" ), outputID ) == false )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.TerrainNotTransformed", "Terrain layer cook: the terrain under the road on '%#' could not be pointed at '%#'", object.getName().c_str(), outputID );
                    return ChangeResult::Failed;
                }
                return ChangeResult::Changed;
            }

            /**
             * @brief 지형 깎기 쿠킹 변환의 곁 출력입니다. 쿠킹본의 깎는 길을 모두 모아 레이어를 지어 원본 높이에 키 순서로 한 번에 덮고, 합친 높이를 높이장 하나로 씁니다.
             * @details 미리보기가 로드 때 넣은 레이어(지형이 늦게 읽히면 빠진다)는 보지 않고 원본에서 다시 짓는다. 로드 순서에 달리지 않는다.
             * @return 깎는 길이 없으면 `Skipped`, 깎인 지형이 둘 이상이거나(쿠킹본마다 출력 하나) 짓거나 쓰지 못하면 오류를 남기고 `Failed` 입니다.
             */
            static CookOutputResult writeCookedHeightfield( const vector<SceneCookObject>& listObject, const AbsolutePath& outputPath )
            {
                using Internal = SplineRoadBuilderInternal;
                // 레이어는 쿠킹 키 순서로 덮는다(겹친 길의 높이가 모으는 순서에 달리지 않게).
                vector<pair<uint64, const SplineRoadComponent*>> listOrdered;
                TerrainComponent*                                pTerrain = nullptr;
                for ( const SceneCookObject& object : listObject )
                {
                    const SplineRoadComponent* const pRoad    = object._pObject->getComponent<SplineRoadComponent>();
                    TerrainComponent* const          pCovered = pRoad != nullptr && ReflectedFieldRead::read<bool>( *pRoad, "_bFlattenTerrain" ) ? Internal::findRoadTerrain( *pRoad ) : nullptr;
                    if ( pCovered == nullptr )
                        continue;
                    if ( pTerrain != nullptr && pCovered != pTerrain )
                    {
                        SW_LOG_ERROR_ID( "SplineRoadBuilder.TerrainLayersSecondTerrain", "Terrain layer cook: the road on '%#' flattens a second terrain - '%#' holds one terrain per cooked scene",
                                         object._pObject->getName().c_str(), outputPath.str() );
                        return CookOutputResult::Failed;
                    }
                    pTerrain = pCovered;
                    listOrdered.emplace_back( object._key, pRoad );
                }
                if ( pTerrain == nullptr )
                    return CookOutputResult::Skipped;
                VectorUtil::sort( listOrdered, []( const pair<uint64, const SplineRoadComponent*>& lhs, const pair<uint64, const SplineRoadComponent*>& rhs )
                { return lhs.first < rhs.first; } );

                // 원본 높이에 모든 길의 레이어를 한 번에 덮는다. 미리보기가 넣은 레이어(로드 순서에 달린다)는 보지 않는다.
                const TerrainHeightfield& heightfield = pTerrain->getHeightfield();
                const uint32              resolution  = heightfield.getResolution();
                vector<float32>           listHeight  = pTerrain->getBaseHeights();
                const TerrainSampleRect   all         = TerrainSampleRect::whole( resolution, resolution );
                for ( const pair<uint64, const SplineRoadComponent*>& ordered : listOrdered )
                {
                    const SplineRoadComponent& road    = *ordered.second;
                    const SplineComponent*     pSpline = road.getOwner().getComponent<SplineComponent>();
                    TerrainHeightLayer         layer;
                    if ( pSpline == nullptr || SplineRoadBuilder::buildTerrainLayer( pSpline->getWorldPath(), road.getShape(), kSplineRoadBuilderField<TerrainFalloff>.read( road ), heightfield, layer ) == false )
                    {
                        SW_LOG_ERROR_ID( "SplineRoadBuilder.TerrainLayerNotBuilt", "Terrain layer cook: the road on '%#' has no usable curve or shape - '%#' is not written", road.getOwner().getName().c_str(),
                                         outputPath.str() );
                        return CookOutputResult::Failed;
                    }
                    layer.applyTo( listHeight, resolution, all );
                }
                HeightfieldAsset data;
                heightfield.makeHeightfieldAsset( listHeight, pTerrain->getHeightMin(), pTerrain->getHeightMax(), data );
                if ( data.saveToFile( outputPath ) == false )
                {
                    SW_LOG_ERROR_ID( "SplineRoadBuilder.HeightfieldNotWritten", "Terrain layer cook failed to write '%#'", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                SW_LOG_INFO_ID( "SplineRoadBuilder.TerrainBaked", "Cooked terrain layers '%#' (%# roads, %#x%# samples)", outputPath.str(), static_cast<uint32>( listOrdered.size() ), resolution, resolution );
                return CookOutputResult::Written;
            }
        };

        /**
         * @class SplineRoadPreview
         * @brief 구운 메시가 없는 길을 그 자리에서 짓는 개발 구현입니다(`ISplineRoadPreview`). 상태가 없다 — 길마다의 상태는 길이 든다(`SplineRoadComponent::PreviewState`).
         */
        class SplineRoadPreview final : public ISplineRoadPreview
        {
        public:
            void rebuild( SplineRoadComponent& road ) override
            {
                rebuildMesh( road );
                flattenTerrain( road );
            }

            void onTick( SplineRoadComponent& road, TickContext& context ) override
            {
                const SplineComponent* const pSpline = road.getOwner().getComponent<SplineComponent>();
                if ( pSpline == nullptr )
                    return;
                const SplineRoadComponent::PreviewState& state = kSplineRoadBuilderField<Preview>.read( road );
                // 지형이 늦게 읽혔거나 다시 읽혔으면(세대가 바뀌었으면) 레이어를 다시 넣는다. 깎기를 끈 길은 곡선 번호만 본다.
                const TerrainComponent* const pTerrain      = ReflectedFieldRead::read<bool>( road, "_bFlattenTerrain" ) ? SplineRoadBuilderInternal::findRoadTerrain( road ) : nullptr;
                const bool                    bTerrainStale = pTerrain != nullptr && ( pTerrain != state._pLayerTerrain || pTerrain->getHeightfieldGeneration() != state._layerTerrainGeneration );
                if ( pSpline->getPathRevision() == state._lastRevision && bTerrainStale == false )
                    return;
                // 메시 컴포넌트 · 지형에 쓰는 일이라 틱 뒤로 미룬다(지형 쓰기는 틱 밖에서만). 지형만 바뀌었으면 메시는 그대로다.
                if ( pSpline->getPathRevision() == state._lastRevision )
                {
                    context.deferPostTickOnComponent( road, []( SplineRoadComponent& target )
                    { flattenTerrain( target ); } );
                    return;
                }
                context.deferPostTickOnComponent( road, []( SplineRoadComponent& target )
                {
                    rebuildMesh( target );
                    flattenTerrain( target );
                } );
            }

            void release( SplineRoadComponent& road, GameObjectManager& manager ) override
            {
                (void)TerrainHeightLayerStack::removeLayerExcept( manager, &road, nullptr ); // 넣은 적이 없는 지형은 뺄 것이 없다
                kSplineRoadBuilderField<Preview>.edit( road )._pLayerTerrain = nullptr;
            }

        private:
            /** @brief 같은 오브젝트의 스플라인 로컬 곡선으로 메시를 짓고 같은 오브젝트의 메시 컴포넌트에 겁니다. 스플라인이 없으면 오류를 한 번 남깁니다. */
            static void rebuildMesh( SplineRoadComponent& road )
            {
                SplineRoadComponent::PreviewState& state   = kSplineRoadBuilderField<Preview>.edit( road );
                const GameObject&                  owner   = road.getOwner();
                const SplineComponent* const       pSpline = road.getOwner().getComponent<SplineComponent>();
                using Problem                              = SplineRoadComponent::PreviewState::Problem;
                if ( pSpline == nullptr )
                {
                    if ( state._reportedProblem != Problem::SplineMissing )
                    {
                        state._reportedProblem = Problem::SplineMissing;
                        SW_LOG_ERROR_ID( "SplineRoadComponent.SplineMissing", "A SplineComponent is required on the same object - the road mesh is not built" );
                    }
                    return;
                }
                state._lastRevision = pSpline->getPathRevision();
                MeshAssetData data;
                if ( SplineRoadBuilder::buildMesh( pSpline->getLocalPath(), road.getShape(), data ) == false )
                {
                    if ( state._reportedProblem != Problem::ShapeUnusable )
                    {
                        state._reportedProblem = Problem::ShapeUnusable;
                        SW_LOG_ERROR_ID( "SplineRoadComponent.ShapeUnusable", "The spline has no usable curve, or the road width, spacing or UV tiling is not above 0, or the bank points are out of order - the road mesh is not built" );
                    }
                    return;
                }
                state._reportedProblem      = Problem::None;
                const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                if ( mesh->setGeometry( std::move( data._listVertex ), std::move( data._listIndex ) ) == false || mesh->setSections( std::move( data._listSection ) ) == false )
                    return; // 까닭은 메시가 남겼다
                // 같은 메시를 나눠 쓰고, 컴포넌트마다 자기 구간(`slot<k>`)을 자기 머티리얼로 그린다.
                owner.forEachComponentOfType<MeshComponent>( [&mesh]( MeshComponent* pMesh )
                { pMesh->setMesh( mesh ); } );
            }

            /** @brief 지형 깎기를 켰으면 길 아래 지형에 이 길의 높이 레이어를 넣고(바꾸고), 껐으면 뺍니다. 지형의 원본 높이는 건드리지 않습니다. */
            static void flattenTerrain( SplineRoadComponent& road )
            {
                SplineRoadComponent::PreviewState& state    = kSplineRoadBuilderField<Preview>.edit( road );
                const SplineComponent* const       pSpline  = road.getOwner().getComponent<SplineComponent>();
                const GameObjectManager* const     pManager = road.findManager();
                TerrainComponent* const            pTerrain = ReflectedFieldRead::read<bool>( road, "_bFlattenTerrain" ) ? SplineRoadBuilderInternal::findRoadTerrain( road ) : nullptr;
                // 길이 다른 지형으로 옮겨 갔거나 깎기를 껐으면 덮는 지형 밖의 모든 지형에서 이 길의 레이어를 뺀다. 원본은 그대로라 옛 자리는 원래 땅이다.
                if ( pManager != nullptr )
                    (void)TerrainHeightLayerStack::removeLayerExcept( *pManager, &road, pTerrain ); // 넣은 적이 없는 지형은 뺄 것이 없다
                state._pLayerTerrain = nullptr;
                if ( pSpline == nullptr || pTerrain == nullptr )
                    return;
                TerrainHeightLayer layer;
                if ( SplineRoadBuilder::buildTerrainLayer( pSpline->getWorldPath(), road.getShape(), kSplineRoadBuilderField<TerrainFalloff>.read( road ), pTerrain->getHeightfield(), layer ) == false )
                    return;
                layer._pSource = &road;
                if ( TerrainHeightLayerStack::setLayer( *pTerrain, std::move( layer ) ) == false )
                    return; // 까닭은 지형이 남겼다
                state._pLayerTerrain          = pTerrain;
                state._layerTerrainGeneration = pTerrain->getHeightfieldGeneration();
            }
        };

        SplineRoadPreview                      s_splineRoadPreview;
        const ISplineRoadPreview::AutoRegister s_splineRoadPreviewAutoRegister{ &s_splineRoadPreview };
        const SceneCookProcessorAutoRegister   s_splineRoadCookAutoRegister{ SplineRoadBuilder::kCookTransform, SplineRoadBuilder::kBakedMeshSuffix, "SplineRoadComponent", &SplineRoadBuilderInternal::bakeObject,
                                                                             &SplineRoadBuilderInternal::writeBakedMesh };
        const SceneCookProcessorAutoRegister   s_splineRoadCollisionCookAutoRegister{ SplineRoadBuilder::kCollisionCookTransform, SplineRoadBuilder::kBakedCollisionSuffix, "SplineRoadComponent",
                                                                                      &SplineRoadBuilderInternal::bakeCollisionObject, &SplineRoadBuilderInternal::writeBakedCollision };
        // 대상 타입이 길인 까닭: 프리팹 부품은 이 이름이 상태 글에 있을 때만 짓는다. 깎는 길이 없는 지형 부품은 바꿀 것이 없다.
        const SceneCookProcessorAutoRegister s_terrainLayerCookAutoRegister{ SplineRoadBuilder::kTerrainCookTransform, SplineRoadBuilder::kCookedHeightfieldSuffix, "SplineRoadComponent",
                                                                             &SplineRoadBuilderInternal::bakeTerrainObject, &SplineRoadBuilderInternal::writeCookedHeightfield };
    } // namespace

    float32 SplineRoadBuilder::computeBankAngle( const SplineRoadShape& shape, float32 fraction, bool bClosed )
    {
        const vector<SplineRoadBankPoint>& listPoint = shape._listBankPoint;
        const size_t                       count     = listPoint.size();
        if ( count == 0 )
            return 0.0f;
        size_t next = 0;
        while ( next < count && listPoint[next]._at <= fraction )
        {
            ++next;
        }
        const bool bBeforeFirst   = next == 0;
        const bool bAfterLast     = next == count;
        const bool bOutsidePoints = bBeforeFirst || bAfterLast;
        const bool bNoWrap        = bClosed == false || count == 1;
        if ( bOutsidePoints && bNoWrap )
            return listPoint[bBeforeFirst ? 0 : count - 1]._angle.radians();
        // 닫힌 곡선은 마지막 점에서 한 바퀴 뒤의 첫 점으로 섞는다.
        const SplineRoadBankPoint& from   = listPoint[bBeforeFirst || bAfterLast ? count - 1 : next - 1];
        const SplineRoadBankPoint& to     = listPoint[bBeforeFirst || bAfterLast ? 0 : next];
        const float32              fromAt = bBeforeFirst ? from._at - 1.0f : from._at;
        const float32              toAt   = bAfterLast ? to._at + 1.0f : to._at;
        const float32              span   = toAt - fromAt;
        const float32              alpha  = span > SplineRoadBuilderInternal::kMinLength ? MathUtil::saturate( ( fraction - fromAt ) / span ) : 0.0f;
        return MathUtil::lerp( from._angle.radians(), to._angle.radians(), alpha );
    }

    uint32 SplineRoadBuilder::findMaterialSlot( const SplineRoadShape& shape, float32 fraction )
    {
        for ( const SplineRoadSection& section : shape._listSection )
        {
            if ( SplineRoadBuilderInternal::isInSection( section, fraction ) )
                return MathUtil::min( section._materialSlot, SplineRoadShape::kMaxMaterialSlotCount - 1 );
        }
        return 0;
    }

    bool SplineRoadBuilder::buildMesh( const SplinePath& path, const SplineRoadShape& shape, MeshAssetData& outData )
    {
        using Internal     = SplineRoadBuilderInternal;
        outData            = MeshAssetData{};
        const bool bUsable = path.isValid() && path.getLength() > Internal::kMinLength && shape._sampleSpacing > 0.0f && shape._uvTileLength > 0.0f && shape._profile._width > 0.0f &&
                             SplineRoadBuilderInternal::hasOrderedBankPoints( shape );
        if ( bUsable == false )
            return false;

        float2 arrPoint[Internal::kProfilePointCount];
        Internal::makeProfile( shape._profile, arrPoint );
        float32 arrU[Internal::kProfilePointCount];
        arrU[0] = 0.0f;
        for ( uint32 index = 1; index < Internal::kProfilePointCount; ++index )
        {
            arrU[index] = arrU[index - 1] + float2::getDistance( arrPoint[index - 1], arrPoint[index] ) / shape._uvTileLength;
        }
        // 선분 (dx, dy) 의 바깥 노멀은 (-dy, dx) 이다. 위 면은 up, 경계석 옆면은 ±right 가 된다. 단면은 고리마다 같아 한 번만 구한다(길이 0 인 선분은 위를 본다).
        float2 arrSegmentNormal[Internal::kProfilePointCount - 1];
        for ( uint32 segment = 0; segment + 1 < Internal::kProfilePointCount; ++segment )
        {
            const float2  delta         = arrPoint[segment + 1] - arrPoint[segment];
            const float32 segmentLength = delta.getLength();
            arrSegmentNormal[segment]   = segmentLength > Internal::kMinLength ? float2{ -delta._y / segmentLength, delta._x / segmentLength } : float2{ 0.0f, 1.0f };
        }

        // 고리를 같은 간격으로 놓는다. 닫힌 곡선의 마지막 고리는 거리 = 길이(첫 고리와 같은 자리)라 v 가 끊기지 않는다.
        const float32 length    = path.getLength();
        const uint32  spanCount = static_cast<uint32>( MathUtil::max( 1.0f, MathUtil::ceil( length / shape._sampleSpacing ) ) );
        const float32 step      = length / static_cast<float32>( spanCount );
        const uint32  ringCount = spanCount + 1;
        outData._listVertex.reserve( static_cast<size_t>( ringCount ) * kProfileVertexCount );
        for ( uint32 ring = 0; ring < ringCount; ++ring )
        {
            const float32            distance  = step * static_cast<float32>( ring );
            const SplinePath::Sample sample    = path.sampleAtDistance( distance );
            const float3             flatRight = sample.getFlatRight();
            const float3             flatUp    = sample._tangent.cross( flatRight ).normalized();
            const float32            angle     = computeBankAngle( shape, distance / length, path.isClosed() );
            const float3             right     = flatRight * MathUtil::cos( angle ) + flatUp * MathUtil::sin( angle );
            const float3             up        = flatUp * MathUtil::cos( angle ) - flatRight * MathUtil::sin( angle );
            const float32            v         = distance / shape._uvTileLength;
            for ( uint32 segment = 0; segment + 1 < Internal::kProfilePointCount; ++segment )
            {
                const float3 normal = right * arrSegmentNormal[segment]._x + up * arrSegmentNormal[segment]._y;
                for ( uint32 end = 0; end < 2; ++end )
                {
                    const float2& point = arrPoint[segment + end];
                    outData._listVertex.push_back( MeshVertex::make( sample._position + right * point._x + up * point._y, normal, float2{ arrU[segment + end], v } ) );
                }
            }
        }

        // 삼각형은 슬롯마다 모은다. 감김은 (b - a) x (c - a) 가 면 노멀이다(진행 방향 x 단면 방향).
        vector<uint32> arrListSlotIndex[SplineRoadShape::kMaxMaterialSlotCount];
        for ( uint32 span = 0; span < spanCount; ++span )
        {
            const uint32    slot      = findMaterialSlot( shape, ( static_cast<float32>( span ) + 0.5f ) * step / length );
            vector<uint32>& listIndex = arrListSlotIndex[slot];
            for ( uint32 segment = 0; segment + 1 < Internal::kProfilePointCount; ++segment )
            {
                const uint32 a = span * kProfileVertexCount + segment * 2;
                const uint32 c = a + 1;
                const uint32 b = a + kProfileVertexCount;
                const uint32 d = b + 1;
                listIndex.insert( listIndex.end(), { a, b, c, c, b, d } );
            }
        }
        for ( uint32 slot = 0; slot < SplineRoadShape::kMaxMaterialSlotCount; ++slot )
        {
            if ( arrListSlotIndex[slot].empty() )
                continue;
            MeshSection section;
            section._name       = hashed_string( Internal::kArrSlotName[slot] );
            section._firstIndex = static_cast<uint32>( outData._listIndex.size() );
            section._indexCount = static_cast<uint32>( arrListSlotIndex[slot].size() );
            outData._listSection.push_back( section );
            outData._listIndex.insert( outData._listIndex.end(), arrListSlotIndex[slot].begin(), arrListSlotIndex[slot].end() );
        }
        return true;
    }

    bool SplineRoadBuilder::buildTerrainLayer( const SplinePath& worldPath, const SplineRoadShape& shape, float32 falloffWidth, const TerrainHeightfield& heightfield, TerrainHeightLayer& outLayer )
    {
        using Internal          = SplineRoadBuilderInternal;
        using TablePoint        = SplinePath::TablePoint;
        outLayer                = TerrainHeightLayer{};
        const uint32 resolution = heightfield.getResolution();
        const bool   bUsable    = heightfield.isValid() && worldPath.isValid() && worldPath.getLength() > Internal::kMinLength && SplineRoadBuilderInternal::hasOrderedBankPoints( shape );
        if ( bUsable == false )
            return false;
        const size_t sampleCount = static_cast<size_t>( resolution ) * resolution;
        outLayer._blend          = TerrainHeightBlend::Replace;
        outLayer._listHeight.assign( sampleCount, 0.0f );
        outLayer._listWeight.assign( sampleCount, 0.0f );

        const float32 halfExtent = shape._profile.getHalfExtent();
        const float32 falloff    = MathUtil::max( 0.0f, falloffWidth );
        const float32 reach      = halfExtent + falloff;
        const float3& origin     = heightfield.getOrigin();
        const float2& cellSize   = heightfield.getCellSize();
        // 샘플마다 가장 가까운 구간의 (수평 거리², 옆 비킴, 가운데 높이, 비율)을 고른다.
        vector<float32> listBestDistSq( sampleCount, MathUtil::kMaxFloat );
        vector<float3>  listBest( sampleCount );

        const vector<TablePoint>& listPoint = worldPath.getTablePoints();
        const uint32              spanCount = worldPath.getTableSpanCount();
        const float32             length    = worldPath.getLength();
        for ( uint32 spanIndex = 0; spanIndex < spanCount; ++spanIndex )
        {
            const TablePoint& from       = listPoint[spanIndex];
            const TablePoint& to         = listPoint[spanIndex + 1 == listPoint.size() ? 0 : spanIndex + 1];
            const float32     minX       = MathUtil::min( from._position._x, to._position._x ) - reach;
            const float32     maxX       = MathUtil::max( from._position._x, to._position._x ) + reach;
            const float32     minZ       = MathUtil::min( from._position._z, to._position._z ) - reach;
            const float32     maxZ       = MathUtil::max( from._position._z, to._position._z ) + reach;
            const int32       lastSample = static_cast<int32>( resolution ) - 1;
            const int32       fromX      = MathUtil::floorToIntClamped<int32>( ( minX - origin._x ) / cellSize._x, 0, lastSample );
            const int32       toX        = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( ( maxX - origin._x ) / cellSize._x ), 0, lastSample );
            const int32       fromZ      = MathUtil::floorToIntClamped<int32>( ( minZ - origin._z ) / cellSize._y, 0, lastSample );
            const int32       toZ        = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( ( maxZ - origin._z ) / cellSize._y ), 0, lastSample );
            for ( int32 sampleZ = fromZ; sampleZ <= toZ; ++sampleZ )
            {
                for ( int32 sampleX = fromX; sampleX <= toX; ++sampleX )
                {
                    const float3                 position = heightfield.getSamplePosition( static_cast<uint32>( sampleX ), static_cast<uint32>( sampleZ ) );
                    const SplinePath::Projection hit      = worldPath.projectFlatOnSpan( position, spanIndex );
                    // 열린 곡선의 양 끝 너머는 깎지 않는다.
                    const bool   bPastStart   = worldPath.isClosed() == false && spanIndex == 0 && hit._spanAlpha < 0.0f;
                    const bool   bPastEnd     = worldPath.isClosed() == false && spanIndex + 1 == spanCount && hit._spanAlpha > 1.0f;
                    const size_t index        = static_cast<size_t>( sampleZ ) * resolution + static_cast<size_t>( sampleX );
                    const bool   bPastOpenEnd = bPastStart || bPastEnd;
                    const bool   bNotCloser   = hit._distanceSq > reach * reach || hit._distanceSq >= listBestDistSq[index];
                    if ( bPastOpenEnd || bNotCloser )
                        continue;
                    listBestDistSq[index] = hit._distanceSq;
                    listBest[index]       = float3{ hit.computeOffset( position ), hit._position._y, hit._distance / length };
                }
            }
        }

        for ( uint32 sampleZ = 0; sampleZ < resolution; ++sampleZ )
        {
            for ( uint32 sampleX = 0; sampleX < resolution; ++sampleX )
            {
                const size_t index = static_cast<size_t>( sampleZ ) * resolution + sampleX;
                if ( listBestDistSq[index] == MathUtil::kMaxFloat )
                    continue;
                const float3& best          = listBest[index];
                const float32 side          = MathUtil::abs( best._x );
                const float32 edge          = MathUtil::clamp( best._x, -halfExtent, halfExtent );
                const float32 roadHeight    = best._y + edge * MathUtil::tan( computeBankAngle( shape, best._z, worldPath.isClosed() ) );
                const float32 weight        = side <= halfExtent || falloff <= 0.0f ? 1.0f : 1.0f - MathUtil::smoothstep( 0.0f, 1.0f, ( side - halfExtent ) / falloff );
                outLayer._listHeight[index] = roadHeight;
                outLayer._listWeight[index] = weight;
                outLayer._rect.include( sampleX, sampleZ );
            }
        }
        return true;
    }

    hashed_string SplineRoadBuilder::makeBakedSectionName( uint64 key )
    {
        StringBuilder<constant::buffer::kMax64> builder;
        builder.appendFormat( "road%#", key );
        return hashed_string( builder.view() );
    }
} // namespace sw
