/**
 * @file RTSMapViewModel.h
 * @brief RTS Map 패널의 ViewModel 입니다 — 붓(도구 · 유닛 · 주인)과 지도 편집 규칙, 열린 씬의 교전 지도 읽기 · 고치기를 맡습니다(ImGui 를 모른다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RTSCatalog;
    struct SkirmishMap;
    struct TileMapData;
} // namespace sw

namespace sw::editor
{
    /** @brief 지도를 누르면 하는 일입니다. */
    ENUM()
    enum class RTSMapTool : uint8
    {
        Place = 0, ///< 고른 유닛을 놓는다
        Remove,    ///< 그 칸의 배치를 지운다
        Start,     ///< 고른 주인의 시작 지점을 옮긴다
        Count,
    };

    /** @brief 편집 한 번의 결과입니다. `Ok` 만 지도를 바꿉니다. */
    ENUM()
    enum class RTSMapEditResult : uint8
    {
        Ok = 0,
        Outside,      ///< 지도 밖
        UnknownUnit,  ///< 카탈로그에 없거나 판에 놓이지 않는 항목(연구)
        UnknownOwner, ///< 시작 지점이 없는 플레이어
        Terrain,      ///< 절벽이거나, 뭍 · 물이 유닛과 맞지 않는다
        Occupied,     ///< 다른 배치와 겹친다
        NoResource,   ///< 추출기를 놓을 간헐천이 없다
        NoCoast,      ///< 해상 유닛을 뽑는 건물이 물가가 아니다
        Nothing,      ///< 바꿀 것이 없다
    };

    /** @brief 지도 칸 하나에 그릴 것입니다. `Player` 는 주인 번호를 더한 값이다. */
    ENUM()
    enum class RTSMapCellType : uint8
    {
        Ground = 0,
        Cliff,
        Water,
        Resource,
        Player,
    };

    /**
     * @class RTSMapViewModel
     * @brief `SkirmishMap` 의 배치 · 시작 지점을 칸 단위로 고칩니다. 지형은 타일맵의 `cliff` · `water` 층이라 Tile Map 창이 칠한다.
     */
    REFLECT( DevReflect )
    class RTSMapViewModel
    {
    public:
        /** @brief View 가 그리는 값입니다. 교전 지도를 읽지 못하면 `_width` 가 0 입니다. */
        struct State
        {
            vector<uint8>  _listCell;   ///< `_width` * `_height` 개, 행 0 이 y 0
            vector<int2>   _listStart;  ///< 플레이어 순서의 시작 칸
            vector<string> _listUnitID; ///< 카탈로그 순서
            int32          _width{ 0 };
            int32          _height{ 0 };
            uint32         _unitIndex{ 0 };
            int32          _owner{ 0 };
            RTSMapTool     _tool{ RTSMapTool::Place };
        };

        REFLECT_BODY( DevReflect );
        RTSMapViewModel();
        ~RTSMapViewModel();

        /** @brief 열린 씬의 교전 지도를 @p outState 에 담습니다. 유닛을 아직 고르지 않았으면 카탈로그의 첫 유닛을 고른다. */
        void gather( State& outState );
        /** @brief 열린 씬의 교전 지도 @p cell 에 붓을 적용하고 되돌리기 한 단계를 남깁니다. 거절하면 까닭을 로그로 남긴다. */
        void paintCell( const int2& cell );
        /** @brief 다음 `gather` 가 카탈로그 · 타일맵을 다시 읽게 합니다. 폴더 감시가 없는 곳과 읽기에 실패한 뒤에 쓴다. */
        void reload();

        void setTool( RTSMapTool tool ) { _tool = tool; }
        void setUnitID( const hashed_string& unitID ) { _unitID = unitID; }
        void setOwner( int32 owner ) { _owner = owner; }

    private:
        [[nodiscard]] RTSMapEditResult place( SkirmishMap& map, const RTSCatalog& catalog, const TileMapData& tileMap, const int2& cell ) const;
        /** @brief 씬이 적은 카탈로그 · 타일맵을 읽어 둡니다(경로와 타일맵 폴더가 그대로면 다시 읽지 않는다). 읽지 못하면 false 입니다. */
        [[nodiscard]] bool refreshAssets( string_view catalogPath, string_view tileMapPath );
        void               watchTileMapFolder();
        void               onTileMapFolderChanged() { _bTileMapStale = SW_TRUE; }
        /** @brief 지금 붓을 @p cell 에 적용합니다. 바꾸지 않았으면 `Ok` 가 아닌 까닭입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        RTSMapEditResult apply( SkirmishMap& map, const RTSCatalog& catalog, const TileMapData& tileMap, const int2& cell ) const;

    private:
        SharedAssetRef<RTSCatalog> _catalog; ///< 다시 읽히면 새 판을 본다
        unique_ptr<TileMapData>    _pTileMap;
        string                     _catalogPath;
        string                     _tileMapPath;
        hashed_string              _unitID; ///< 놓을 유닛
        int32                      _owner;  ///< 놓을 플레이어(자원은 주인 없이 놓인다)
        RTSMapTool                 _tool;
        uint8                      _bTileMapStale : 1;
        Subscription               _tileMapWatch; ///< 타일맵은 공유 캐시가 없어 Tile Map 창의 저장을 폴더 감시로 안다
    };
} // namespace sw::editor
