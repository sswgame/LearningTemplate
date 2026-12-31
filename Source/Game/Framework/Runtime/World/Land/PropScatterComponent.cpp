#include "pch.h"

#include "Game/Framework/Runtime/World/Land/PropScatterComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    namespace
    {
        /** @brief 자리 하나에 모델 · 크기 · 요를 정해 목록에 넣습니다. 마스크 모양 안이면 모델만 꺼내고 넣지 않는다(뒤 자리의 난수가 밀리지 않게). */
        void plant( const PropScatterParams& params, const float3& position, DeterministicRandom32& inoutRandom, vector<PropScatterPlacement>& outListPlacement )
        {
            const optional<int32> modelIndex = inoutRandom.pickWeightedIndex( params._listModel, []( const FoliageMesh& model )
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
            return unexpected( Error{ Error::Type::InvalidArgument, pMessage, detail.view() } );
        }
    } // namespace

    expected<void> PropScatterPlacement::validateModels( const vector<FoliageMesh>& listModel, string_view componentMaterial )
    {
        for ( size_t modelIndex = 0; modelIndex < listModel.size(); ++modelIndex )
        {
            const FoliageMesh& model = listModel[modelIndex];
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
        if ( settings._spacing <= 0.0f || params._listModel.empty() )
            return;
        DeterministicRandom32 random{ settings._seed };
        const float3          regionMin = settings._regionMin;
        const float3          regionMax = settings._regionMax;
        const float32         spacing   = settings._spacing;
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

    PropScatterComponent::PropScatterComponent( GameObject& owner )
        : Component{ owner }
        , _listPendingPlacement{}
        , _listPendingModel{}
        , _nextPlacementIndex{ 0 }
    {
    }

    void PropScatterComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( findMutableManager() == nullptr )
            return;
        collectPendingPlacements();
        // 핫 리로드가 모두 복원했으면 그대로 쓴다. 다 세우기 전에 리로드했으면 수가 모자라므로 처음부터 다시 세운다.
        if ( isEverySpawnedPropAlive() && _listSpawned.size() == _listPendingPlacement.size() )
        {
            clearPendingPlacements();
            return;
        }
        despawnProps();
        _listSpawned.reserve( _listPendingPlacement.size() );
    }

    bool PropScatterComponent::continueBeginPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr && _nextPlacementIndex < _listPendingPlacement.size() )
        {
            const PropScatterPlacement placement = _listPendingPlacement[_nextPlacementIndex];
            ++_nextPlacementIndex;
            spawnProp( *pManager, placement );
        }
        if ( _nextPlacementIndex < _listPendingPlacement.size() )
            return false;
        clearPendingPlacements();
        return true;
    }

    void PropScatterComponent::onWorldOriginShifted( const float3& delta )
    {
        if ( getOwner().getPrimarySceneComponent() != nullptr )
            return; // 남은 자리가 프레임 기준이라 프레임과 함께 간다
        for ( PropScatterPlacement& placement : _listPendingPlacement )
        {
            placement._position = placement._position + delta;
        }
    }

    void PropScatterComponent::onEndPlay()
    {
        clearPendingPlacements();
        despawnProps();
        Component::onEndPlay();
    }

    PropScatterParams PropScatterComponent::makeParams() const
    {
        PropScatterParams params;
        params._listModel                 = _listModel;
        params._settings                  = _settings;
        GameObject&              owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager != nullptr )
        {
            // 씬 컴포넌트가 있으면 영역은 그 프레임 기준이라 원점이 옮겨질 때 프레임과 함께 간다. 없으면 데이터의 영역은 절대 자리라 지금 월드 원점 기준으로 놓는다
            // (놓은 소품은 루트라 원점이 옮겨지면 함께 옮는다). 프레임 영역에서도 원점을 빼면 한 번 더 밀린다.
            const SceneComponent* const pFrame = owner.getPrimarySceneComponent();
            if ( pFrame == nullptr )
            {
                const WorldOrigin& origin   = pManager->getWorldOrigin();
                params._settings._regionMin = origin.toLocal( _settings._regionMin );
                params._settings._regionMax = origin.toLocal( _settings._regionMax );
            }
            // 마스크 볼륨은 월드에 놓인다. 소품은 씬 컴포넌트 아래 로컬로 서므로(`spawnProp`) 볼륨을 그 좌표로 옮겨 같은 자리를 비운다.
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

    void PropScatterComponent::collectPendingPlacements()
    {
        clearPendingPlacements();
        const expected<void> models = PropScatterPlacement::validateModels( _listModel, _materialPath );
        if ( models.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PropScatter.InvalidModels", "Prop scatter '%#' is not spawned: %#", _propName.c_str(), models.error() );
            return;
        }
        PropScatterPlacement::computePlacements( makeParams(), _listPendingPlacement );
        _listPendingModel = _listModel; // 자리의 모델 번호는 이 목록의 것이다 — 세우는 사이에 `setModels` 가 와도 어긋나지 않는다
    }

    void PropScatterComponent::clearPendingPlacements()
    {
        _listPendingPlacement.clear();
        _listPendingModel.clear();
        _nextPlacementIndex = 0;
    }

    void PropScatterComponent::spawnProp( GameObjectManager& manager, const PropScatterPlacement& placement )
    {
        GameObject* pProp = manager.createGameObject( hashed_string( _propName.c_str() ) );
        if ( pProp == nullptr )
            return;
        pProp->setTransient( true ); // 시작할 때 규칙에서 다시 흩뿌린다 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
        MeshComponent* pMesh = pProp->addComponent<MeshComponent>();
        if ( pMesh == nullptr )
        {
            manager.destroyGameObject( pProp );
            return;
        }
        // 이 오브젝트에 씬 컴포넌트가 있으면 영역은 그 기준이다 — 하위 레벨로 얹은 씬의 장식이 얹은 자리에 선다. 없으면 월드 좌표다.
        SceneComponent* const pFrame = getOwner().getPrimarySceneComponent();
        const FoliageMesh&    model  = _listPendingModel[static_cast<size_t>( placement._modelIndex )];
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
