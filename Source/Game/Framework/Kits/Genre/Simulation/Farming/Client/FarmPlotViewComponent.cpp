#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmPlotGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/SimulationViewSync.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FarmPlotGameModeComponent;
    class GameObjectManager;

    namespace
    {
        /** @brief 밭 칸의 모습(색)입니다. 칸 오브젝트는 그대로 두고 색만 바꾼다(`SimulationViewSync` 는 오브젝트가 서고 지는 것만 본다). 클래스의 `findFarmTileVisual` 이 쓰므로 클래스 앞에 둔다. */
        enum class FarmTileVisual : uint8
        {
            Grass = 0,
            Tilled,
            Watered,
            Ready,
        };
    } // namespace

    /**
     * @class FarmPlotViewComponent
     * @brief 밭 칸마다 판 하나를 세우고 칸 상태(풀 · 갈림 · 물 줌 · 다 익음)의 색을 입힙니다. 밭이 바뀐 때(`getFieldRevision`)에 선 판의 색만 제자리에서 바꾼다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farm Plot View",
             Tooltip = "Client side of a farm plot: spawns the field tiles of the Farm Plot Game Mode on the same object and sends the fast forward input to it" )
    class FarmPlotViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kHalfTile = 0.5f;

        static FarmTileVisual findFarmTileVisual( const FarmTile& tile )
        {
            if ( tile._bReady != SW_FALSE )
                return FarmTileVisual::Ready;
            if ( tile._bWatered != SW_FALSE )
                return FarmTileVisual::Watered;
            return tile._bTilled != SW_FALSE ? FarmTileVisual::Tilled : FarmTileVisual::Grass;
        }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit FarmPlotViewComponent( GameObject& owner );
        ~FarmPlotViewComponent() override;

    protected:
        /** @brief 플레이가 끝날 때 세운 모습을 모두 걷습니다. 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 빨리 감기 입력을 넘기고, 밭이 바뀌었으면 모습을 맞춥니다. */
        void updateView( GameObjectManager& manager, FarmPlotGameModeComponent& director );
        void submitInput( const GameModeInput& input, FarmPlotGameModeComponent& director );
        /** @brief 밭의 칸마다 판이 서 있게 하고(없는 칸만 세운다), 칸 상태의 색을 선 판에 입힙니다. 색은 오브젝트를 바꾸지 않고 제자리에서 바꾼다. */
        void syncTiles( GameObjectManager& manager, const FarmPlotGameModeComponent& director );
        /** @brief 칸 하나를 @p center(절대 자리)에 세웁니다. 프리팹을 읽지 못하면 빈 핸들입니다. */
        GameObjectHandle spawnTile( GameObjectManager& manager, const float3& center );
        /** @brief 칸 모습 @p look 의 선형 틴트입니다. */
        const float4& findLookColor( FarmTileVisual look ) const;

    private:
        PROPERTY( Category = "Prefabs", DisplayName = "Tile Prefab", Tooltip = "One tile view (a mesh)" )
        AssetRef<PrefabAsset> _tilePrefab{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fast Forward Action", Tooltip = "InputMap action held to fast-forward the clock (required)" )
        hashed_string _fastForwardAction{};
        PROPERTY( Required, ColorHDR, Category = "Look", DisplayName = "Ready Color", Tooltip = "Linear tile tint when the crop is fully grown (above 1 brightens)" )
        float4 _readyColor{}; ///< 메시 정점 색이 이미 흙색이라 상태 색은 그 위에 곱하는 선형 틴트다. 1 을 넘으면 밝힌다
        PROPERTY( Required, ColorHDR, Category = "Look", DisplayName = "Watered Color", Tooltip = "Linear tile tint when watered" )
        float4 _wateredColor{};
        PROPERTY( Required, ColorHDR, Category = "Look", DisplayName = "Tilled Color", Tooltip = "Linear tile tint when tilled" )
        float4 _tilledColor{};
        PROPERTY( Required, ColorHDR, Category = "Look", DisplayName = "Grass Color", Tooltip = "Linear tile tint before it is tilled (above 1 brightens)" )
        float4 _grassColor{};
        PROPERTY( Category = "Look", DisplayName = "Tile Spacing", Tooltip = "Distance between field tiles", Min = 0.01, Units = m )
        float32 _tileSpacing{ 1.0f };

        PROPERTY( Transient )
        MaterialTintCache _tintCache;
        PROPERTY( Transient )
        SimulationViewSync<bool> _tileViews; ///< 칸 번호(y × 너비 + x) → 판이 서 있는가(색은 `syncTiles` 가 제자리에서 맞춘다)
        PROPERTY( Transient )
        uint32 _shownRevision; ///< 맞춘 밭의 판(0 이면 아직 — 열린 디렉터의 판은 1 부터다)
    };

    FarmPlotViewComponent::FarmPlotViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&FarmPlotViewComponent::updateView, &FarmPlotViewComponent::submitInput>() )
        , _tintCache{}
        , _tileViews{}
        , _shownRevision{ 0 }
    {
    }

    FarmPlotViewComponent::~FarmPlotViewComponent() = default;

    void FarmPlotViewComponent::destroyViews( GameObjectManager& manager )
    {
        _tileViews.destroyAll( manager );
        _shownRevision = 0;
    }

    void FarmPlotViewComponent::updateView( GameObjectManager& manager, FarmPlotGameModeComponent& director )
    {
        dispatchInput( manager, director );
        if ( _shownRevision == director.getFieldRevision() )
            return;
        syncTiles( manager, director );
        _shownRevision = director.getFieldRevision();
    }

    void FarmPlotViewComponent::submitInput( const GameModeInput& input, FarmPlotGameModeComponent& director )
    {
        (void)director.submitFastForward( input.isActionDown( _fastForwardAction ) ); // 열린 판인지는 위에서 보았다
    }

    void FarmPlotViewComponent::syncTiles( GameObjectManager& manager, const FarmPlotGameModeComponent& director )
    {
        const FarmField&   field    = director.getField();
        const GridTopology topology = field.getTopology();
        for ( int32 y = 0; y < topology._height; ++y )
        {
            for ( int32 x = 0; x < topology._width; ++x )
            {
                _tileViews.show( topology.toOffset( x, y ), field.findTile( x, y ) != nullptr );
            }
        }
        _tileViews.flush( manager, [this, &manager, topology]( size_t tileIndex, bool )
        {
            const int2    cell = topology.toCell( static_cast<int32>( tileIndex ) );
            const float32 x    = static_cast<float32>( cell._x ) + kHalfTile;
            const float32 y    = static_cast<float32>( cell._y ) + kHalfTile;
            return spawnTile( manager, float3{ x * _tileSpacing, 0.0f, y * _tileSpacing } );
        } );
        // 색은 칸 상태를 따라 바뀐다 — 오브젝트를 지우고 다시 세우지 않고 선 판의 틴트만 갈아 낀다(같은 인스턴스면 아무 일도 하지 않는다).
        const vector<SimulationViewSync<bool>::Slot>& listSlot = _tileViews.getSlots();
        for ( size_t tileIndex = 0; tileIndex < listSlot.size(); ++tileIndex )
        {
            GameObject* const     pView = manager.resolveGameObject( listSlot[tileIndex]._object );
            MeshComponent* const  pMesh = pView != nullptr ? pView->getComponent<MeshComponent>() : nullptr;
            const int2            cell  = topology.toCell( static_cast<int32>( tileIndex ) );
            const FarmTile* const pTile = field.findTile( cell._x, cell._y );
            if ( pMesh == nullptr || pTile == nullptr )
                continue;
            if ( _tintCache.applyLinear( *pMesh, findLookColor( findFarmTileVisual( *pTile ) ) ) == false )
                SW_LOG_ERROR_ONCE_ID( "FarmPlotView.TileWithoutMaterial", "[FarmPlot]: prefab '%#' has a mesh without a material - it keeps the prefab colour", _tilePrefab.c_str() );
        }
    }

    const float4& FarmPlotViewComponent::findLookColor( FarmTileVisual look ) const
    {
        if ( look == FarmTileVisual::Ready )
            return _readyColor;
        if ( look == FarmTileVisual::Watered )
            return _wateredColor;
        return look == FarmTileVisual::Tilled ? _tilledColor : _grassColor;
    }

    GameObjectHandle FarmPlotViewComponent::spawnTile( GameObjectManager& manager, const float3& center )
    {
        GameObject* const pView = _tilePrefab.empty() == false ? PrefabCache::spawnInScene( manager, _tilePrefab, SpawnLifetime::Derived, "FarmPlotTile" ) : nullptr;
        if ( pView == nullptr )
            return GameObjectHandle{}; // 읽지 못한 까닭은 프리팹 캐시가 남겼다
        MeshComponent* const pMesh = pView->getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setZeroOriginPosition( center ); // 밭 자리는 절대 자리다
        return pView->getHandle();
    }
} // namespace sw

#include "FarmPlotViewComponent.cpp.gen.inl"
