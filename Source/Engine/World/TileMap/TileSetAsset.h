/**
 * @file TileSetAsset.h
 * @brief 타일셋(`.tileset.xml`)입니다. 아틀라스 셀, 애니메이션 타일, 규칙 타일(이웃 규칙 자동 타일링), 충돌, 이동 비용을 담습니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class Texture2D;
    class XMLDocument;
    class XMLNode;

    /**
     * @struct TileVisual
     * @brief 셀 하나가 보일 모습입니다. 아틀라스 셀 하나이거나, 셀 여럿을 일정 속도로 넘기는 애니메이션입니다(유니티의 Animated Tile, Godot 의 타일 애니메이션).
     */
    struct TileVisual
    {
        /** @brief 읽기가 받는 fps 상한입니다. 화면 주사율보다 빠른 넘김은 보이지 않고, 상한이 있어야 프레임 번호(시각 × fps)가 정수 범위 안에 남는다. */
        static constexpr float32 kMaxFramesPerSecond = 120.0f;

        vector<int32> _listFrameCell; ///< 아틀라스 셀 번호입니다(행 우선, 0 = 왼쪽 위). 하나면 정지 타일입니다.
        float32       _framesPerSecond{ 0.0f };

        /** @brief 애니메이션이면 true 를 반환합니다(셀이 둘 이상이고 속도가 0 보다 큽니다). */
        bool isAnimated() const { return _listFrameCell.size() > 1 && _framesPerSecond > 0.0f; }
        /** @brief 재생 시각 @p elapsed 에 보일 아틀라스 셀을 반환합니다. 셀이 없으면(읽기가 거절하는 고치는 중의 모습) 비어 있습니다. */
        SW_API optional<int32> computeCellAt( Duration elapsed ) const;
    };

    /**
     * @enum TileNeighborRule
     * @brief 규칙 타일의 이웃 한 셀에 거는 조건입니다(유니티 RuleTile 의 This, NotThis, 상관없음). 패턴 글자는 'o', 'x', '.' 입니다.
     */
    ENUM()
    enum class TileNeighborRule : uint8
    {
        Any = 0, ///< '.' 이며 보지 않습니다.
        Same,    ///< 'o' 이며 같은 규칙 타일이어야 합니다.
        Other,   ///< 'x' 이며 같은 규칙 타일이 아니어야 합니다(빈 셀이거나 다른 브러시).
        Count,
    };

    /**
     * @struct TileRule
     * @brief 규칙 하나입니다. 이웃 여덟 셀의 조건과, 조건이 맞으면 보일 모습을 담습니다.
     * @details 이웃 순서는 왼위, 위, 오위, 왼, 오, 왼아래, 아래, 오아래다(`kNeighborOffset`). XML 의 `pattern` 은 세 줄을 공백으로 나눈 아홉 글자이고
     *          가운데 글자는 보지 않는다. 예를 들면 `".x. xoo .o."` 이다.
     */
    struct TileRule
    {
        TileNeighborRule _arrNeighbor[8]{};
        TileVisual       _visual;

        /** @brief 이웃 조건 하나의 패턴 글자(`.` · `o` · `x`)입니다. 파일 읽기 · 쓰기와 에디터 단추가 이 하나를 쓴다 — 파일과 화면이 같은 글자다. */
        SW_API static utf8 getPatternCharacter( TileNeighborRule rule );
    };

    /**
     * @struct TileBrush
     * @brief 칠할 수 있는 것 하나입니다. 그냥 타일(모습 하나)이거나 규칙 타일(이웃에 따라 모습이 바뀜)입니다. 맵은 셀마다 브러시를 칠합니다.
     */
    struct TileBrush
    {
        hashed_string    _name;
        TileVisual       _defaultVisual; ///< 그냥 타일의 모습이다. 규칙 타일은 어느 규칙도 맞지 않을 때의 모습이다.
        vector<TileRule> _listRule;      ///< 비어 있으면 그냥 타일이다. 앞 규칙이 먼저 맞는다.
        /// @brief 파일에 `navCost` 를 적지 않은 브러시의 비용입니다(읽기 `TileBrushParams::_navCost` 의 기본값 · 쓰기의 생략 기준).
        static constexpr uint8 kDefaultNavCost = 1;

        uint8 _navCost{ kDefaultNavCost }; ///< 이동 비용이다(1..254, 255 는 막힘이며 `NavGrid` 와 같은 값이다). 단단한 타일은 막힘이다.
        uint8 _bSolid{ SW_FALSE };
        uint8 _bOutsideIsSame{ SW_FALSE }; ///< 맵 밖 이웃을 같은 타일로 볼지 정한다(가장자리에 테두리를 그리지 않으려면 켠다).

        /** @brief 규칙 타일이면 true 입니다. */
        bool isRuleTile() const { return _listRule.empty() == false; }
    };

    /** @brief `<TileSet>` 루트의 칸입니다. 그림 셀 수(`columns` × `rows`)와 타일 한 칸의 월드 크기(`tileSize`)는 모두 양수다(적지 않으면 1). */
    REFLECT()
    struct SW_API TileSetRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        AssetRef<Texture2D> _atlas;
        PROPERTY()
        AssetRef<Texture2D> _normalAtlas;
        PROPERTY( Min = 1 )
        int32 _columns{ 1 };
        PROPERTY( Min = 1 )
        int32 _rows{ 1 };
        PROPERTY( Min = 0.0001 )
        float32 _tileSize{ 1.0f };

        TileSetRootParams();
    };

    /** @brief 브러시 · 규칙의 그림 칸입니다. `frames`(+ `fps`)를 적으면 애니메이션이고, 아니면 `cell` 하나다. 둘 다 없으면 읽기 오류다. */
    REFLECT()
    struct SW_API TileVisualParams
    {
        REFLECT_BODY();

        PROPERTY()
        optional<int32> _cell{};
        PROPERTY( Name = "frames" )
        vector<int32> _listFrameCell{};
        /** @brief 상한(`TileVisual::kMaxFramesPerSecond`)은 `TileSetContent::validate` 가 본다 — 에디터가 고친 값도 같은 규칙이다. */
        PROPERTY( Min = 0.0 )
        optional<float32> _fps{};
    };

    /** @brief `<Tile>` · `<RuleTile>` 의 칸입니다. 그림 칸은 기반(`TileVisualParams`)이다. */
    REFLECT()
    struct SW_API TileBrushParams : public TileVisualParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        bool _bSolid{ false };
        /** @brief 길 찾기 이동 비용입니다(255 는 막힘 — `NavGrid`). 기본값은 `TileBrush::kDefaultNavCost` 와 같아야 한다. */
        PROPERTY( Min = 1, Max = 255 )
        int32 _navCost{ 1 };
        /** @brief 이웃 규칙에서 지도 밖을 무엇으로 볼지입니다(`same` · `empty`, 비우면 empty). */
        PROPERTY()
        string _outside{};
    };

    /** @brief `<RuleTile><Rule pattern>` 의 칸입니다. 그림 칸은 기반(`TileVisualParams`)이다. */
    REFLECT()
    struct SW_API TileRuleParams : public TileVisualParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _pattern{};
    };

    /**
     * @struct TileSetContent
     * @brief 타일셋 파일 한 벌의 내용입니다. 읽기(`TileSetAsset::loadFromDetachedText`)가 채우고 쓰기(`saveToString`)가 같은 형식으로 씁니다 — 에디터는 이 사본을 고쳐 쓰고, 런타임은 쓴 글을 다시 읽는다.
     * @details 규칙(아틀라스 밖 셀 · 같은 이름 · 규칙 없는 규칙 타일 · fps 없는 애니메이션 · 칸 수)은 `validate` 한 곳이다. 읽기도 이것으로 판정하므로 에디터가 보이는 문제와 로드 오류가 갈리지 않는다.
     */
    struct SW_API TileSetContent
    {
        string            _name{}; ///< 루트의 `name`(표시용, 비어도 된다)
        string            _atlasPath{};
        string            _normalAtlasPath{};
        vector<TileBrush> _listBrush{};
        float32           _tileSize{ 1.0f };
        int32             _columnCount{ 1 };
        int32             _rowCount{ 1 };

        /** @brief 이름의 브러시 순번입니다. 없으면 비어 있습니다. */
        optional<uint32> findBrush( const hashed_string& name ) const;
        /** @brief 아틀라스 셀 수(`columns` × `rows`)입니다. */
        int32 getCellCount() const { return _columnCount * _rowCount; }
        /**
         * @brief 규칙 위반을 모두 @p context 에 오류(`TileSet.Invalid`)로 적습니다. 하나도 없으면 읽을 수 있는 내용입니다.
         * @details 결과의 프로퍼티 이름은 문제가 난 자리의 경로다(`makeIssuePath` — 타일셋 전체면 비어 있다). 읽기는 이것을 로그로 내고, 에디터는 그 브러시 · 규칙 옆에 보인다.
         */
        void validate( ValidationContext& context ) const;
        /** @brief 검사 결과의 자리 경로입니다: 브러시면 `_listBrush[2]`, 그 규칙이면 `_listBrush[2]._listRule[1]`, 타일셋 전체면 빈 글입니다. */
        static string makeIssuePath( const optional<int32>& brushIndex, const optional<int32>& ruleIndex );
        /**
         * @brief `.tileset.xml` 글로 씁니다. 읽기와 같은 스키마(`TileSetRootParams` · `TileBrushParams` · `TileRuleParams`)로 쓰고 기본값과 같은 칸은 적지 않습니다.
         * @details 모습은 셀이 하나면 `cell`, 둘 이상이면 `frames` + `fps` 다. 규칙의 `pattern` 은 세 줄 아홉 글자이고 가운데는 '.' 다.
         */
        string saveToString() const;
    };

    /**
     * @class TileSetAsset
     * @brief 아틀라스 하나와 그 셀로 만든 브러시 목록입니다. 유니티의 Tile Palette, Rule Tile, Animated Tile, Godot 의 TileSet(terrain, animation, physics,
     *        navigation layer)에 해당합니다.
     * @details 형식은 다음과 같다.
     *          `<TileSet atlas="..." normalAtlas="..."? columns="8" rows="8" tileSize="1">`
     *          `  <Tile name="dirt" cell="5" solid="true"/>`
     *          `  <Tile name="water" frames="12 13 14 15" fps="4" navCost="40"/>`
     *          `  <RuleTile name="ground" cell="5" solid="true" outside="same"> <Rule pattern=".x. xoo .o." cell="0"/> ... </RuleTile>`
     *          `</TileSet>`
     *          모르는 요소나 속성, 같은 이름의 브러시 둘, 아틀라스 밖 셀, 아홉 글자가 아닌 패턴은 읽기 오류다.
     */
    class SW_API TileSetAsset
    {
        friend struct AssetTypeLoader;

    public:
        /** @brief 이웃 여덟 셀의 (dx, dy) 입니다. y 는 아래로 자랍니다(맵의 행 순서). 규칙의 `_arrNeighbor` 순서입니다. */
        static constexpr int32 kNeighborOffset[8][2] = {
            {-1, -1},
            { 0, -1},
            { 1, -1},
            {-1,  0},
            { 1,  0},
            {-1,  1},
            { 0,  1},
            { 1,  1},
        };

        /** @brief 타일셋 파일의 접미사입니다. */
        static constexpr string_view kExtension = ".tileset.xml";
        /** @brief 타일셋 파일의 루트 요소 이름입니다. */
        static constexpr const utf8* kXMLRootName = "TileSet";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `TileSetAsset.cpp` 의 공유 캐시 줄). 접미사가 있어 에디터 종류 · 콘텐츠 브라우저가 타일셋 편집 창으로 연다. */
        static constexpr AssetTypeDesc kAssetType{ "TileSetAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief XML 본문을 읽습니다. 형식이 틀리거나 규칙 위반(`TileSetContent::validate`)이 있으면 오류를 남기고 false 이며 내용은 바뀌지 않습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /**
         * @brief 형식만 읽어 @p outContent 를 채웁니다(모르는 요소 · 속성 · 패턴 글자 · 빠진 모습은 오류). 규칙 위반(`validate`)은 보지 않습니다.
         * @details `loadFromDetachedText` 의 앞 절반이다. 에디터의 되돌리기 글은 편집 중의 상태라 위반(밖으로 나간 셀 등)이 든 채로 돌아와야 해 이것으로 읽는다.
         */
        [[nodiscard]] static bool parseContent( string_view xmlText, string_view sourceName, TileSetContent& outContent );
        /** @brief 읽은 내용입니다. 에디터는 이것을 복사해 고친다. */
        const TileSetContent& getContent() const { return _content; }

        /** @brief 아틀라스 텍스처 경로입니다. */
        const string& getAtlasPath() const { return _content._atlasPath; }
        /** @brief 아틀라스와 같은 셀 배치의 노멀 맵 경로입니다(빛을 받는 타일). 비어 있으면 없습니다. */
        const string& getNormalAtlasPath() const { return _content._normalAtlasPath; }
        int32         getColumnCount() const { return _content._columnCount; }
        int32         getRowCount() const { return _content._rowCount; }
        /** @brief 타일 한 셀의 월드 크기입니다. */
        float32 getTileSize() const { return _content._tileSize; }
        /** @brief 아틀라스 셀의 UV 사각형 (u, v, 폭, 높이) 입니다. */
        float4 computeCellUVRect( int32 cell ) const { return computeCellUVRect( _content, cell ); }
        /** @brief @p content 의 아틀라스 셀 UV 사각형입니다(에디터가 저장 전 사본으로 그린다 — 런타임과 같은 셀 해석). */
        static float4 computeCellUVRect( const TileSetContent& content, int32 cell );

        /** @brief 브러시 목록입니다. */
        const vector<TileBrush>& getBrushes() const { return _content._listBrush; }
        /** @brief 이름의 브러시 순번입니다. 없으면 비어 있습니다. */
        optional<uint32> findBrush( const hashed_string& name ) const { return _content.findBrush( name ); }

        /**
         * @brief 셀 하나의 모습을 고릅니다. 그냥 타일은 그 모습이고, 규칙 타일은 이웃 조건이 맞는 첫 규칙입니다(없으면 기본 모습).
         * @param listBrushIndex 셀마다 브러시 순번 + 1 (0 = 빈 셀)입니다. 행 우선이고 y 는 아래로 갑니다.
         * @return 모습을 반환합니다. 빈 셀이거나 모르는 브러시면 nullptr 입니다.
         */
        const TileVisual* resolveVisual( const vector<uint16>& listBrushIndex, int32 width, int32 height, int32 x, int32 y ) const;

    private:
        /** @brief 에셋 경로의 타일셋을 읽습니다. 실패하면 오류를 남기고 false 이며 내용은 바뀌지 않습니다. 종류의 로더(공유 캐시)만 부른다 — 쓰는 쪽은 `SharedAssetCache<TileSetAsset>::load` 로 한 벌을 쥔다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief `<TileSet>` 루트를 내용으로 옮깁니다(형식만). 글 입구와 에셋 입구가 함께 쓰고, 틀린 곳은 @p context 에 적습니다. */
        [[nodiscard]] static bool readRoot( const XMLDocument& doc, const XMLNode& root, ValidationContext& context, TileSetContent& outContent );
        /** @brief 형식 뒤의 규칙(`validate`)을 보고 통과하면 내용을 들인다. 실패하면 오류를 남기고 내용은 바뀌지 않는다. */
        [[nodiscard]] bool applyContent( TileSetContent&& loaded, string_view sourceName );

    private:
        TileSetContent _content;
    };

    /**
     * @brief 타일셋을 경로마다 한 벌 나눠 줍니다("TileSetAsset", 인스턴스화는 `TileSetAsset.cpp`).
     * @details 다시 읽기는 떼어 낸다(`Detach`) — 쥔 쪽은 칸마다 브러시 번호를 지어 두므로 브러시 목록이 제자리에서 바뀌면 번호가 어긋난다.
     *          쥔 쪽(`TileMapComponent`)은 다시 읽은 횟수가 바뀌면 새 객체를 받아 번호 · 배치를 다시 짓는다(유니티 Tile Palette · Godot TileSet 리소스 한 벌, 기억에 의존).
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, TileSetAsset );
} // namespace sw
