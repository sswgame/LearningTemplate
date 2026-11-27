/**
 * @file TileMapComponent.h
 * @brief 타일맵(`TileMapXMLData` 의 타일 레이어 + `.tileset.xml`)을 그리고 충돌 · 그림자 외곽선 · 이동 비용을 만드는 컴포넌트입니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Asset/Cache/AssetReloadWatch.h"
#include "Engine/Foundation/PhysicsHandle.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Physics/IPhysicsSceneFwd.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/TileMap/TileGridUtil.h"
#include "Engine/TileMap/TileMapXMLData.h"
#include "Engine/TileMap/TileSetAsset.h"

namespace sw
{

    struct PhysicsShapeDesc2D;
    struct TileMapXMLData;
    class Material;
    class SceneComponent;
    class SpriteInstanceBatch;
    class ValidationContext;

    /**
     * @class TileMapComponent
     * @brief 타일 레이어를 칸마다 스프라이트 하나로 그립니다(한 텍스처 · 한 머티리얼이라 한 배치). 규칙 타일은 이웃에 따라 모습을 고르고, 애니메이션 타일은
     *        틱마다 프레임을 넘기며, 단단한 칸은 병합한 사각형 바디(물리)와 외곽선(2D 그림자)이 됩니다.
     * @details 유니티 Tilemap + TilemapRenderer + TilemapCollider2D(+ Composite), Godot TileMapLayer(렌더 · physics · navigation layer)의 자리입니다.
     *
     *          맵의 행 0 이 위이고 칸 (x, y) 의 가운데는 오브젝트 원점에서 ((x + 0.5)·s, −(y + 0.5)·s) 입니다(s = 타일셋의 `tileSize`). 오브젝트의
     *          월드 트랜스폼을 따릅니다. 플레이 중에는 `setTileBrush` 로 칠할 수 있습니다 — 칠한 칸과 이웃 여덟 칸의 규칙을 다시 고르고 바디 · 외곽선을 다시 만듭니다.
     *
     *          청크. 칸은 한 변 `kChunkSize` 칸의 청크로 나뉘고 청크마다 그리기 배치 하나입니다(`TileChunkGrid`). 칠한 칸이 없는 청크는 배치를 만들지 않아
     *          성긴 큰 맵이 칸 수만큼 항목을 들지 않습니다(유니티 Tilemap 의 Chunk 모드). 플레이 중 빈 청크에 칠하면 그 청크의 배치는 틱 뒤에 만들어집니다.
     *
     *          편집 중 미리보기. 상태를 읽은 뒤(`onPostLoad`)와 맵 · 머티리얼 · 정렬을 바꿀 때 그리기 배치를 만듭니다 — 에디터에서 플레이 전에도 보입니다.
     *          물리 바디는 `rebuild`(플레이 시작)만 만듭니다. 편집 중에는 틱이 없으므로 오브젝트를 옮긴 뒤의 칸 자리는 다음 미리보기 갱신에 따라옵니다.
     */
    REFLECT( Category = "Rendering 2D", DisplayName = "Tile Map Renderer", Tooltip = "Draws a tile layer with rule and animated tiles and builds its colliders", Meta = "Icon=TileMap" )
    class SW_API TileMapComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;
        /// @brief 청크 한 변의 칸 수입니다.
        static constexpr int32 kChunkSize = 32;
        /// @brief 한 레이어의 칸 수 상한입니다(1024 × 1024). 칠한 칸만 항목을 들지만 칸마다 브러시 번호 · 애니메이션 표시는 듭니다.
        static constexpr size_t kMaxCellCount = 1024 * 1024;

        TileMapComponent();
        /** @brief 청크 배치를 놓습니다. */
        virtual ~TileMapComponent() override;

        /** @brief 그리기 배치를 놓습니다(편집 중 미리보기도 여기서 끝납니다). */
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 맵을 읽고 그리기 배치를 만듭니다 — 편집 중 미리보기입니다. */
        void onPostLoad() override;
        void onBeginPlay() override;
        /** @brief 물리 바디를 뺍니다. 그리기 배치는 컴포넌트가 떨어질 때(`onUnregister`) 놓습니다. */
        void onEndPlay() override;
        /** @brief 애니메이션 타일의 프레임을 넘기고, 오브젝트가 움직였으면 칸 자리를 다시 놓습니다. */
        void onTick( TickContext& context ) override;
        /** @brief 켜고 끄면(`_bActive`) 칸 배치를 더티로 — 빌더가 다시 본다. 맵 · 머티리얼 · 정렬이 바뀌면 미리보기를 다시 만든다. */
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 소유 오브젝트를 켜고 끄면 칸 배치를 더티로 — 빌더가 다시 본다. */
        void onOwnerActiveInHierarchyChanged() override;

        /** @brief `_tileMapPath` 의 맵과 그 타일셋을 읽습니다. 읽으면 true 입니다(배치 · 바디는 `rebuild` 가 만듭니다). */
        [[nodiscard]] bool loadTileMap();
        /** @brief 이미 읽은 데이터로 맵을 쓰게 합니다(테스트 · 절차 생성). @p pTileSet 이 nullptr 이면 맵을 쓰지 않습니다. */
        void setTileMapData( const TileMapXMLData& map, shared_ptr<const TileSetAsset> pTileSet );
        /** @brief 청크마다의 스프라이트 배치를 (다시) 만들고 모든 칸 · 바디 · 외곽선을 맞춥니다. 바디는 그리기 배치와 따로 짓습니다. 읽지 않았거나 그리기 배치를 못 만들면 false 입니다. */
        bool rebuild();
        /** @brief 칸에 브러시를 칠합니다(빈 이름은 지우기). 그 칸과 이웃의 모습 · 바디 · 외곽선을 다시 맞춥니다. 모르는 브러시 · 맵 밖은 false 입니다. */
        bool setTileBrush( int32 x, int32 y, string_view brushName );
        /** @brief 맵을 읽은 뒤 칠한 칸(`setTileBrush`)의 자리와 브러시 이름입니다. 칠하지 않은 맵은 쓰는 것이 없습니다. */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief `serializeState` 의 바이트를 되돌립니다 — 읽은 맵 위에 다시 칠합니다. */
        void restoreState( vector<uint8>&& bytes );

        /** @brief 칸 하나가 지금 보이는 아틀라스 칸입니다(빈 칸이면 -1). 시각은 애니메이션 시각입니다. */
        optional<int32> getDisplayedCell( int32 x, int32 y ) const;
        /** @brief 칸 가운데의 월드 자리입니다. */
        float3 computeCellCenter( int32 x, int32 y ) const;
        /** @brief 병합된 충돌 사각형(칸 단위)입니다. */
        const vector<TileRect>& getSolidRects() const { return _listSolidRect; }
        /** @brief 외곽선 토막(칸 꼭짓점 단위)입니다. */
        const vector<TileEdge>& getOutlineEdges() const { return _listOutlineEdge; }
        /** @brief 외곽선 토막을 월드 (x0, y0, x1, y1) 로 옮깁니다. 바깥쪽 방향은 @p outListOutward 에 같은 순서로 넣습니다. */
        void computeWorldOutline( vector<float4>& outListSegment, vector<float2>& outListOutward ) const;
        /** @brief 칸마다 이동 비용(`NavGrid` 와 같은 값)을 만듭니다. */
        void computeNavCosts( vector<uint8>& outListCost ) const;
        /** @brief 청크마다 정적 바디입니다(청크 번호 순, 단단한 칸이 없는 청크는 무효 핸들). 바디 하나에 그 청크의 병합 사각형마다 셰이프 하나입니다. */
        const vector<PhysicsBodyHandle>& getChunkBodies() const { return _listChunkBody; }
        /** @brief 청크 수입니다(배치를 만들지 않은 빈 청크 포함). */
        uint32 getChunkCount() const { return static_cast<uint32>( _listChunkBatch.size() ); }
        /** @brief 맵 데이터입니다. */
        const TileMapXMLData& getTileMap() const { return _map; }
        /** @brief 타일셋입니다. 읽기 전에는 빈 타일셋(브러시 없음)입니다. */
        const TileSetAsset& getTileSet() const;

        void setTileMapPath( string_view path ) { _tileMapPath = string( path ); }
        void setMaterialPath( string_view path ) { _materialPath = path; }
        void setSorting( const hashed_string& layerName, int32 orderInLayer );
        void setGenerateColliders( bool bGenerate ) { _bGenerateColliders = bGenerate; }

    private:
        /** @brief `_sortingLayer` 가 정렬 레이어 표에 있는지 봅니다(`SortingLayerNameValidation`). */
        void validateSortingLayer( ValidationContext& context ) const;
        /** @brief `_colliderMaterial` 이 물리 재질 표에 있는지 봅니다(`PhysicsNameValidation`). */
        void validateColliderMaterial( ValidationContext& context ) const;

    private:
        /** @brief 청크 배치를 모두 놓고, 칠한 칸이 있는 청크만 다시 만들어 모든 칸을 놓습니다. 바디는 건드리지 않습니다. 관리자가 없으면 false 입니다. */
        bool rebuildChunks();
        /** @brief 청크 하나의 배치를 만듭니다(이미 있으면 그대로). 만들었거나 있으면 true 입니다. */
        [[nodiscard]] bool ensureChunkBatch( int32 chunkIndex );
        /** @brief 청크 배치를 모두 놓습니다. */
        void releaseChunks();
        /** @brief 청크 안의 칸을 모두 다시 놓습니다. */
        void refreshChunkCells( int32 chunkIndex );
        /** @brief 칸 하나의 스프라이트 항목을 맞춥니다(모습 · 자리 · 보임). 배치가 없는 청크에 보일 칸이 생기면 그 청크를 틱 뒤에 만듭니다. */
        void refreshCellEntry( int32 x, int32 y );
        /** @brief 단단한 칸 표시에서 외곽선 · 병합 사각형을 다시 구하고 모든 청크 바디를 다시 만듭니다(읽기 · 다시 짓기). */
        void refreshCollision();
        /** @brief 칸을 칠해 바뀐 청크를 표시합니다 — 바디는 다음 틱에 그 청크만 한 번 다시 만든다(`flushCollision`). */
        void markCollisionDirty( int32 chunkIndex );
        /** @brief 표시된 청크 바디만 다시 만들고 외곽선 · 병합 사각형을 다시 구합니다. 한 프레임에 여러 칸을 칠해도 한 번이다. */
        void flushCollision();
        /** @brief 청크 하나의 정적 바디(셰이프 여럿, 맵 원점 기준)를 맞춥니다. 바디가 있으면 셰이프만 가고, 없으면 만들고, 단단한 칸이 없으면 놓습니다. */
        void rebuildChunkBody( int32 chunkIndex, const vector<uint8>& listSolid, IPhysicsScene2D& scene );
        /** @brief 청크 하나의 병합 사각형 셰이프를 지금 축 배율(`_colliderScale`)로 @p outListShape 에 붙입니다(맵 원점 기준). */
        void appendChunkShapes( int32 chunkIndex, const vector<uint8>& listSolid, vector<PhysicsShapeDesc2D>& outListShape ) const;
        /**
         * @brief 오브젝트가 움직였으면 바디들을 그 자리 · 회전으로 옮깁니다. 배율이 바뀌었으면 바디는 두고 셰이프만 갑니다(`IPhysicsBodyScene::setBodyShape` —
         *        다시 만들면 맵에 닿아 있던 쌍마다 끝 → 시작이 난다, 감사 S-4).
         */
        void followOwnerTransform();
        /** @brief 오브젝트 월드 행렬의 2D 자리 · 회전 · 축 배율입니다(바디는 배율을 갖지 않아 셰이프에 곱한다). */
        void computeColliderFrame( float2& outOrigin, float32& outAngle, float2& outScale ) const;
        /** @brief 만든 물리 바디를 모두 뺍니다. */
        void removePhysicsBodies();
        /** @brief 오브젝트의 월드 행렬입니다(장면 컴포넌트가 없으면 단위 행렬). */
        float4x4 getOwnerWorld() const;
        size_t   getIndexOf( int32 x, int32 y ) const { return static_cast<size_t>( y ) * static_cast<size_t>( _map._width ) + static_cast<size_t>( x ); }

        PROPERTY( Category = "Tile Map", DisplayName = "Tile Map", Tooltip = "Tile map XML whose tile layer is drawn" )
        AssetRef<TileMapXMLData> _tileMapPath;
        PROPERTY( Category = "Tile Map", DisplayName = "Material", Tooltip = "Sprite material for the tiles (point filter or lit). Empty uses the engine default tile map material" )
        AssetRef<Material> _materialPath; ///< 비면 엔진 기본 에셋 표의 `_tileMapMaterial` 이다
        PROPERTY( DefaultName, Category = "Sorting", DisplayName = "Sorting Layer", Tooltip = "Sorting layer name from render2d.xml", Validate = validateSortingLayer )
        hashed_string _sortingLayer{ "Default" };
        PROPERTY( Category = "Sorting", DisplayName = "Order In Layer", Tooltip = "Draw order inside the sorting layer", Min = -32767.0, Max = 32767.0 )
        int32 _orderInLayer;
        PROPERTY( Category = "Physics", DisplayName = "Collider Layer", Tooltip = "Collision layer of the merged solid rectangles" )
        int32 _colliderLayer;
        /** @brief 단단한 타일 바디의 물리 재질입니다 — 표면 질의(`SurfaceSample`)가 이 이름으로 표면 종류(발소리 · 발자국 · 이동 계수)를 고른다(타일맵의 표면 어댑터). 비면 첫 재질. */
        PROPERTY( Category = "Physics", DisplayName = "Collider Material", Tooltip = "Physics material of the solid tile bodies; also the surface kind footsteps read. Empty: the first material", Validate = validateColliderMaterial )
        hashed_string _colliderMaterial;
        PROPERTY( Category = "Physics", DisplayName = "Generate Colliders", Tooltip = "Turn solid tiles into merged rectangle bodies" )
        bool _bGenerateColliders;

        SW_TRANSIENT TileMapXMLData    _map;                                    ///< 읽은 맵에 칠한 것을 얹은 것. 맵 파일과 칠한 칸에서 다시 선다
        shared_ptr<const TileSetAsset> _pTileSet;                               ///< 읽은 타일셋(공유 캐시의 한 벌). 읽기 전이면 nullptr
        SW_TRANSIENT TileChunkGrid     _chunkGrid;                              ///< 칸 → 청크 배치
        SW_CODEC_STATE vector<uint8> _listPaintedFlag;                          ///< 칸마다 맵을 읽은 뒤 칠했는지(`serializeState` 가 그 칸의 브러시 이름을 싣는다)
        SW_TRANSIENT vector<uint16> _listBrushIndex;                            ///< 칸마다 타일셋 브러시 번호 + 1 (0 = 빈 칸)
        SW_TRANSIENT vector<uint8> _listAnimatedFlag;                           ///< 칸마다 `_listAnimatedCell` 에 들었는지(찾기를 선형 탐색으로 하지 않는다)
        SW_TRANSIENT vector<uint32> _listAnimatedCell;                          ///< 애니메이션 모습을 보이는 칸 번호
        SW_TRANSIENT vector<TileRect> _listSolidRect;                           ///< 병합한 충돌 사각형
        SW_TRANSIENT vector<TileEdge> _listOutlineEdge;                         ///< 외곽선 토막
        SW_TRANSIENT vector<PhysicsBodyHandle> _listChunkBody;                  ///< 청크마다 2D 물리 정적 바디 하나(셰이프 여럿, 빈 청크는 무효 핸들) — 맵 원점에 놓아 오브젝트를 따라 옮긴다
        SW_TRANSIENT vector<uint8> _listChunkDirty;                             ///< 칠해서 바디를 다시 만들 청크(`flushCollision`)
        SW_TRANSIENT float2        _colliderScale;                              ///< 바디 셰이프를 만든 배율 — 바뀌면 다시 만든다
        SW_TRANSIENT vector<unique_ptr<SpriteInstanceBatch>> _listChunkBatch;   ///< 청크마다 배치(빈 청크는 nullptr). 청크 안 칸마다 항목 하나
        SW_TRANSIENT float4x4                                _lastOwnerWorld;   ///< 마지막으로 칸을 놓은 오브젝트 월드 행렬
        const SceneComponent*                                _pLastOwnerRoot;   ///< `_lastOwnerWorld` 를 읽은 장면 컴포넌트(비교만 한다 — 번호는 같은 칸끼리만 견준다)
        SW_TRANSIENT uint32                                  _lastOwnerVersion; ///< 그때의 월드 변경 번호 — 같으면 행렬을 읽어 비교하지 않는다
        SW_TRANSIENT AssetReloadWatch<TileSetAsset> _tileSetReload;             ///< 타일셋을 받을 때의 타일셋 캐시 다시 읽기 횟수(바뀌면 새 객체를 받아 다시 짓는다)
        SW_TRANSIENT float32                        _elapsedSeconds;            ///< 애니메이션 시각
        SW_TRANSIENT uint8                          _bLoaded;                   ///< 맵 · 타일셋을 읽었는가
        SW_TRANSIENT uint8                          _bChunkBuildQueued;         ///< 빈 청크에 칠해 배치를 틱 뒤에 만들기로 했는가
        SW_TRANSIENT uint8                          _bCollisionDirty;           ///< 표시된 청크가 있는가(`flushCollision`)
    };
} // namespace sw
