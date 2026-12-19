#include "pch.h"

#include "Game/Framework/Runtime/World/Land/PropScatterComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Visual/Component/MeshComponent.h"
#include "Engine/Visual/Component/MeshSectionComponent.h"

#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

namespace sw
{
    namespace
    {
        /** @brief 자리 하나에 모델 · 크기 · 요를 정해 목록에 넣습니다. 마스크 모양 안이면 모델만 꺼내고 넣지 않는다(뒤 자리의 난수가 밀리지 않게). */
        void plant( const PropScatterParams& params, const float3& position, GameRandom& inoutRandom, vector<PropScatterPlacement>& outListPlacement )
        {
            const optional<int32> modelIndex = inoutRandom.pickWeightedIndex( params._listModel, []( const PropScatterModel& model )
            { return model._weight; } );
            if ( PlacementScatter::isExcluded( params._listMaskShape, position ) )
                return;
            PropScatterPlacement placement;
            placement._position = position;
            placement._scale    = params._settings._scaleMin + inoutRandom.nextFloat() * ( params._settings._scaleMax - params._settings._scaleMin );
            placement._yaw      = inoutRandom.nextFloat() * MathUtil::kTwoPi;
            if ( modelIndex.has_value() == false )
                return;
            placement._modelIndex = *modelIndex;
            outListPlacement.push_back( placement );
        }

        /** @brief [min, max] 를 @p spacing 간격으로 걸을 때의 칸 수(끝 포함)입니다. 거꾸로면 0, 끝이 무한대 · NaN 이면 유한하지 않은 값입니다. */
        float64 countGridCells( float32 minValue, float32 maxValue, float32 spacing )
        {
            return MathUtil::max<float64>( 0.0, MathUtil::floor( ( static_cast<float64>( maxValue ) - minValue ) / spacing ) + 1.0 );
        }

        /** @brief 모델 목록 검사 실패입니다. @p pMessage 는 고정 글, 대상은 @p pFormat 으로 짓는다. */
        template <typename... TArgs>
        unexpected<Error> makeModelError( const char* pMessage, const char* pFormat, const TArgs&... args )
        {
            StringBuilder<constant::buffer::kMax128> detail;
            detail.appendFormat( pFormat, args... );
            return unexpected( Error{ ErrorKind::InvalidArgument, pMessage, detail.view() } );
        }

        /**
         * @brief 월드 좌표 표면(지형)을 프레임 로컬 평면으로 묻는 어댑터입니다. 로컬 (u, v) 를 월드로 옮겨 묻고 높이 · 법선을 프레임 로컬로 되돌린다.
         * @details 소품 영역이 씬 컴포넌트 기준이면 지형은 월드라 그대로 물으면 엉뚱한 자리를 읽고 높이가 프레임 y 만큼 어긋난다.
         */
        class FramedPlacementSurface final : public IPlacementSurface
        {
        public:
            FramedPlacementSurface( const IPlacementSurface& worldSurface, const float4x4& frameToWorld )
                : _worldSurface{ worldSurface }
                , _frameToWorld{ frameToWorld }
                , _worldToFrame{ frameToWorld.inverse() }
            {
            }

            [[nodiscard]] bool sampleSurface( const float2& planePosition, PlacementSurfaceSample& outSample ) const override
            {
                const float3 world = float3::transform( float3{ planePosition._x, 0.0f, planePosition._y }, _frameToWorld );
                if ( _worldSurface.sampleSurface( float2{ world._x, world._z }, outSample ) == false )
                    return false;
                outSample._height = float3::transform( float3{ world._x, outSample._height, world._z }, _worldToFrame )._y;
                outSample._normal = float3::transformVector( outSample._normal, _worldToFrame ).normalizeOr( float3{ 0.0f, 1.0f, 0.0f }, MathUtil::kEpsilon );
                return true;
            }

        private:
            const IPlacementSurface& _worldSurface;
            float4x4                 _frameToWorld;
            float4x4                 _worldToFrame;
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> PropScatterPlacement::validateModels( const vector<PropScatterModel>& listModel, string_view componentMaterial )
    {
        for ( size_t modelIndex = 0; modelIndex < listModel.size(); ++modelIndex )
        {
            const PropScatterModel& model = listModel[modelIndex];
            if ( model._meshID.empty() )
                return makeModelError( "the model has no mesh (model index)", "%#", modelIndex );
            if ( model._listSection.empty() )
                continue;
            if ( componentMaterial.empty() == false )
                return makeModelError( "the model lists section materials and the component also sets a material - set one of them", "%#", model._meshID.c_str() );
            for ( size_t sectionIndex = 0; sectionIndex < model._listSection.size(); ++sectionIndex )
            {
                const MeshSectionMaterial& section = model._listSection[sectionIndex];
                if ( section._sectionName.empty() || section._materialPath.empty() )
                    return makeModelError( "the model section needs both a section name and a material (mesh, section index)", "%#, %#", model._meshID.c_str(), sectionIndex );
            }
            const MeshSectionMaterial* const pRepeated = VectorUtil::findDuplicateBy<&MeshSectionMaterial::_sectionName>( model._listSection );
            if ( pRepeated != nullptr )
                return makeModelError( "the model lists a section twice (mesh, section)", "%#, %#", model._meshID.c_str(), pRepeated->_sectionName.c_str() );
        }
        return {};
    }

    void PropScatterPlacement::computePlacements( const PropScatterParams& params, vector<PropScatterPlacement>& outListPlacement )
    {
        outListPlacement.clear();
        const PropScatterSettings& settings = params._settings;
        if ( settings._mode == PropScatterMode::Rules )
        {
            computeRulePlacements( params, nullptr, outListPlacement );
            return;
        }
        if ( settings._spacing <= 0.0f || params._listModel.empty() )
            return;
        GameRandom    random{ settings._seed };
        const float3  regionMin = settings._regionMin;
        const float3  regionMax = settings._regionMax;
        const float32 spacing   = settings._spacing;
        // 두 축 칸 수(끝 포함)를 먼저 세어 상한을 본다. 끝이 거꾸로면 0 칸이라 루프가 돌지 않는다.
        const float64 columnCount = countGridCells( regionMin._x, regionMax._x, spacing );
        const float64 rowCount    = countGridCells( regionMin._z, regionMax._z, spacing );
        const float64 cellCount   = settings._mode == PropScatterMode::Fill ? columnCount * rowCount : 2.0 * ( columnCount + rowCount );
        if ( MathUtil::isFinite( cellCount ) == false || cellCount > PropScatterPlacement::kMaxPlacementCount )
        {
            SW_LOG_ERROR_ID( "PropScatter.TooManyPlacements", "prop scatter with spacing %# needs %# placements - more than %#, nothing is placed", spacing, cellCount,
                             PropScatterPlacement::kMaxPlacementCount );
            return;
        }
        if ( settings._mode == PropScatterMode::Fill )
        {
            for ( int32 zIndex = 0; regionMin._z + static_cast<float32>( zIndex ) * spacing <= regionMax._z; ++zIndex )
            {
                const float32 z = regionMin._z + static_cast<float32>( zIndex ) * spacing;
                for ( int32 xIndex = 0; regionMin._x + static_cast<float32>( xIndex ) * spacing <= regionMax._x; ++xIndex )
                {
                    const float32 x       = regionMin._x + static_cast<float32>( xIndex ) * spacing;
                    const float32 offsetX = random.nextFloat() * settings._inwardJitter;
                    const float32 offsetZ = random.nextFloat() * settings._inwardJitter;
                    plant( params, float3{ x + offsetX, regionMin._y, z + offsetZ }, random, outListPlacement );
                }
            }
            return;
        }
        // 가장자리 — 아래 · 위 변을 x 로 걷고, 왼쪽 · 오른쪽 변을 z 로 걷는다(모서리는 아래 · 위 변이 맡는다). 안쪽으로만 흔든다.
        for ( int32 xIndex = 0; regionMin._x + static_cast<float32>( xIndex ) * spacing <= regionMax._x; ++xIndex )
        {
            const float32 x       = regionMin._x + static_cast<float32>( xIndex ) * spacing;
            const float32 bottomX = x + random.nextFloat() * settings._alongJitter;
            const float32 bottomZ = regionMin._z + random.nextFloat() * settings._inwardJitter;
            plant( params, float3{ bottomX, regionMin._y, bottomZ }, random, outListPlacement );
            const float32 topX = x + random.nextFloat() * settings._alongJitter;
            const float32 topZ = regionMax._z - random.nextFloat() * settings._inwardJitter;
            plant( params, float3{ topX, regionMin._y, topZ }, random, outListPlacement );
        }
        for ( int32 zIndex = 0; ( regionMin._z + spacing ) + static_cast<float32>( zIndex ) * spacing < regionMax._z; ++zIndex )
        {
            const float32 z     = ( regionMin._z + spacing ) + static_cast<float32>( zIndex ) * spacing;
            const float32 leftX = regionMin._x + random.nextFloat() * settings._inwardJitter;
            const float32 leftZ = z + random.nextFloat() * settings._alongJitter;
            plant( params, float3{ leftX, regionMin._y, leftZ }, random, outListPlacement );
            const float32 rightX = regionMax._x - random.nextFloat() * settings._inwardJitter;
            const float32 rightZ = z + random.nextFloat() * settings._alongJitter;
            plant( params, float3{ rightX, regionMin._y, rightZ }, random, outListPlacement );
        }
    }

    void PropScatterPlacement::computeRulePlacements( const PropScatterParams& params, const IPlacementSurface* pSurface, vector<PropScatterPlacement>& outListPlacement )
    {
        outListPlacement.clear();
        if ( params._listModel.empty() )
            return;
        vector<float32> listWeight;
        listWeight.reserve( params._listModel.size() );
        for ( const PropScatterModel& model : params._listModel )
        {
            listWeight.push_back( model._weight );
        }
        const PropScatterSettings& settings = params._settings;
        AABB2D                     region;
        region._min = float2{ settings._regionMin._x, settings._regionMin._z };
        region._max = float2{ settings._regionMax._x, settings._regionMax._z };
        // 표면이 없으면 영역 y 의 평면이다 — 마스크 모양 · 높이 필터가 놓을 높이를 그대로 본다.
        const FlatPlacementSurface flat( settings._regionMin._y );
        vector<PlacementInstance>  listInstance;
        PlacementScatter::scatter( settings._rule, region, pSurface != nullptr ? pSurface : &flat, params._listMaskShape, listWeight, listInstance );
        outListPlacement.reserve( listInstance.size() );
        for ( const PlacementInstance& instance : listInstance )
        {
            PropScatterPlacement placement;
            placement._position   = float3{ instance._planePosition._x, instance._height, instance._planePosition._y };
            placement._scale      = instance._scale;
            placement._yaw        = instance._yaw;
            placement._modelIndex = instance._entryIndex;
            outListPlacement.push_back( placement );
        }
    }

    PropScatterComponent::PropScatterComponent()
    {
    }

    void PropScatterComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        // 시작이 틱 안이어도(플레이 중에 붙었다) 틱 뒤에 세운다. 그 사이에 컴포넌트가 사라질 수 있으니 핸들로 다시 찾는다.
        pManager->executeOrDeferPostTickOnComponent( *this, []( PropScatterComponent& scatter )
        {
            // 핫 리로드가 복원한 것이 있으면 그대로 쓴다.
            if ( scatter.isEverySpawnedPropAlive() == false )
                scatter.spawnProps();
        } );
    }

    void PropScatterComponent::onEndPlay()
    {
        despawnProps();
        Component::onEndPlay();
    }

    PropScatterParams PropScatterComponent::makeParams() const
    {
        PropScatterParams params;
        params._listModel                 = _listModel;
        params._settings                  = _settings;
        GameObject* const        pOwner   = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager != nullptr )
        {
            // 씬 컴포넌트가 있으면 영역은 그 프레임 기준이라 원점이 옮겨질 때 프레임과 함께 간다. 없으면 데이터의 영역은 절대 자리라 지금 월드 원점 기준으로 놓는다
            // (놓은 소품은 루트라 원점이 옮겨지면 함께 옮는다). 프레임 영역에서도 원점을 빼면 한 번 더 밀린다.
            const SceneComponent* const pFrame = pOwner->getPrimarySceneComponent();
            if ( pFrame == nullptr )
            {
                const WorldOrigin& origin   = pManager->getWorldOrigin();
                params._settings._regionMin = origin.toLocal( _settings._regionMin );
                params._settings._regionMax = origin.toLocal( _settings._regionMax );
            }
            // 마스크 볼륨은 월드에 놓인다. 소품은 씬 컴포넌트 아래 로컬로 서므로(`spawnProps`) 볼륨을 그 좌표로 옮겨 같은 자리를 비운다.
            // shortcut: 시작할 때의 볼륨만 본다. 플레이 중 옮긴 볼륨은 다음 시작까지 반영되지 않는다(식생 `collectExclusionShapes` 와 같다).
            MaskVolumeComponent::collectPlacedShapes( *pManager, MaskChannel::Placement, params._listMaskShape );
            if ( pFrame != nullptr )
            {
                const float4x4 frameToWorld = pFrame->getWorldMatrix();
                for ( PlacedVolumeShape& shape : params._listMaskShape )
                {
                    shape = shape.toFrameSpace( frameToWorld );
                }
            }
        }
        return params;
    }

    void PropScatterComponent::spawnProps()
    {
        despawnProps();
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const expected<void> models = PropScatterPlacement::validateModels( _listModel, _materialPath );
        if ( models.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PropScatter.InvalidModels", "Prop scatter '%#' is not spawned: %#", _propName.c_str(), models.error() );
            return;
        }
        vector<PropScatterPlacement> listPlacement;
        const PropScatterParams      params = makeParams();
        // 이 오브젝트에 씬 컴포넌트가 있으면 영역은 그 기준이다 — 하위 레벨로 얹은 씬의 장식이 얹은 자리에 선다. 없으면 월드 좌표다.
        SceneComponent* const pFrame = pOwner->getPrimarySceneComponent();
        // 규칙 모드는 영역 가운데 아래의 지형을 표면으로 읽는다(없으면 영역 y 의 평면). 지형은 월드라 프레임 영역이면 가운데를 월드로 옮겨 찾고 프레임 평면으로 묻는다.
        const float4x4          frameToWorld = pFrame != nullptr ? pFrame->getWorldMatrix() : float4x4::Identity;
        const float3            worldCenter  = float3::transform( ( params._settings._regionMin + params._settings._regionMax ) * 0.5f, frameToWorld );
        const TerrainComponent* pTerrain     = params._settings._mode == PropScatterMode::Rules ? TerrainComponent::findTerrainAt( *pManager, worldCenter._x, worldCenter._z ) : nullptr;
        if ( pTerrain != nullptr )
        {
            const TerrainPlacementSurface terrain( pTerrain->getHeightfield() );
            const FramedPlacementSurface  framed( terrain, frameToWorld );
            PropScatterPlacement::computeRulePlacements( params, pFrame != nullptr ? static_cast<const IPlacementSurface*>( &framed ) : &terrain, listPlacement );
        }
        else
        {
            PropScatterPlacement::computePlacements( params, listPlacement ); // 지형 없는 규칙 모드는 영역 y 의 평면으로 돈다
        }
        _listSpawned.reserve( listPlacement.size() );
        const hashed_string propName( _propName.c_str() );
        for ( const PropScatterPlacement& placement : listPlacement )
        {
            GameObject* pProp = pManager->createGameObject( propName );
            if ( pProp == nullptr )
                continue;
            pProp->setTransient( true ); // 시작할 때 규칙에서 다시 흩뿌린다 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
            MeshComponent* pMesh = pProp->addComponent<MeshComponent>();
            if ( pMesh == nullptr )
            {
                pManager->destroyGameObject( pProp );
                continue;
            }
            const PropScatterModel& model = _listModel[static_cast<size_t>( placement._modelIndex )];
            pMesh->setMeshID( model._meshID );
            pMesh->setLocalPosition( placement._position );
            pMesh->setLocalRotation( float3{ 0.0f, placement._yaw, 0.0f } );
            pMesh->setLocalScale( float3{ placement._scale, placement._scale, placement._scale } );
            if ( pFrame != nullptr && pMesh->attachToComponent( pFrame ) == false )
                SW_LOG_ERROR_ID( "PropScatter.PropNotAttached", "Prop scatter '%#' could not attach a prop to its own object - the prop stays at the region coordinates", _propName.c_str() );
            if ( model._listSection.empty() )
            {
                if ( _materialPath.empty() == false )
                    pMesh->setMaterialPath( _materialPath );
            }
            else
            {
                // 첫 구간은 주 메시 컴포넌트가, 나머지는 같은 메시를 빌리는 구간 컴포넌트가 자기 머티리얼로 그린다.
                pMesh->setSectionName( hashed_string( model._listSection[0]._sectionName.c_str() ) );
                pMesh->setMaterialPath( model._listSection[0]._materialPath );
                for ( size_t sectionIndex = 1; sectionIndex < model._listSection.size(); ++sectionIndex )
                {
                    const MeshSectionMaterial&  section  = model._listSection[sectionIndex];
                    MeshSectionComponent* const pSection = pProp->addComponent<MeshSectionComponent>();
                    if ( pSection == nullptr )
                        continue;
                    pSection->setSectionName( hashed_string( section._sectionName.c_str() ) );
                    pSection->setMaterialPath( section._materialPath );
                    if ( pSection->attachToComponent( pMesh ) == false )
                        SW_LOG_ERROR_ID( "PropScatter.SectionNotAttached", "Prop scatter '%#' could not attach section '%#' to its mesh", _propName.c_str(), section._sectionName.c_str() );
                }
            }
            _listSpawned.push_back( pProp->getHandle() );
        }
    }

    bool PropScatterComponent::isEverySpawnedPropAlive() const
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || _listSpawned.empty() )
            return false;
        for ( const GameObjectHandle& handle : _listSpawned )
        {
            if ( pManager->resolveGameObject( handle ) == nullptr )
                return false;
        }
        return true;
    }

    void PropScatterComponent::despawnProps()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObjects( _listSpawned );
        _listSpawned.clear();
    }
} // namespace sw
