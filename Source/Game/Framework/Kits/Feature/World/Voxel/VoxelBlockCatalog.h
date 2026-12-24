/**
 * @file VoxelBlockCatalog.h
 * @brief 블록 종류를 정의합니다(*.voxelblocks.xml). 면마다 아틀라스 타일, 색, 단단함, 통과 여부를 가집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 월드에 들어가는 블록 번호입니다. 0 은 공기, 나머지는 카탈로그 순서(1 부터)입니다. 실행 중에만 쓰는 번호라 세이브에는 블록 id 로 적습니다(`VoxelWorld` 팔레트). */
    using VoxelBlockIndex = uint8;

    /** @brief 공기 블록 번호입니다. */
    constexpr VoxelBlockIndex kVoxelAirBlock = 0;

    /** @brief 블록 면입니다. 순서가 곧 `VoxelBlockDef::_arrFaceTile` 의 인덱스입니다. */
    enum class VoxelFace : uint8
    {
        PositiveX = 0,
        NegativeX,
        PositiveY, ///< 윗면
        NegativeY, ///< 아랫면
        PositiveZ,
        NegativeZ
    };

    /** @brief 면의 개수입니다. */
    constexpr int32 kVoxelFaceCount = 6;

    /** @brief 블록이 신호 회로(`VoxelSignal`)에서 맡는 일입니다. */
    ENUM()
    enum class VoxelSignalRole : uint8
    {
        None = 0,
        LeverOff,
        LeverOn,
        Wire,
        WireOn,
        Piston,
        PistonOn,
        Sensor
    };

    /** @brief 정수 블록 좌표입니다. 월드 단위이며 블록 하나가 1입니다. */
    struct VoxelCoord
    {
        int32 _x{ 0 };
        int32 _y{ 0 };
        int32 _z{ 0 };

        /** @brief 월드 위치 @p position 이 든 블록입니다. */
        static VoxelCoord fromPosition( const float3& position )
        {
            return VoxelCoord{ GridTopology::floorToCoordinate( position._x ), GridTopology::floorToCoordinate( position._y ), GridTopology::floorToCoordinate( position._z ) };
        }

        constexpr bool       operator==( const VoxelCoord& other ) const { return _x == other._x && _y == other._y && _z == other._z; }
        constexpr bool       operator!=( const VoxelCoord& other ) const { return ( *this == other ) == false; }
        constexpr VoxelCoord operator+( const VoxelCoord& other ) const { return VoxelCoord{ _x + other._x, _y + other._y, _z + other._z }; }
    };
} // namespace sw

namespace sw
{
    /** @brief 면이 바라보는 방향(단위 정수 벡터)입니다. */
    SW_KIT_API VoxelCoord getVoxelFaceOffset( VoxelFace face );

    /**
     * @brief 블록 한 종입니다.
     * @details 면마다 아틀라스의 타일 번호를 따로 가집니다. 풀 블록은 윗면이 풀, 옆면이 풀 섞인 흙, 아랫면이 흙입니다.
     *          색은 정점 색에 곱해지는 틴트입니다. 그래서 같은 회색 타일을 돌과 자갈에 다른 색으로 나눠 쓸 수 있습니다.
     *          `_bOpaque` 가 아니면 이웃 면을 가리지 않습니다. 잎과 유리가 해당합니다.
     */
    REFLECT()
    struct VoxelBlockDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string          _name{};
        VoxelBlockIndex _index{ kVoxelAirBlock };        ///< 카탈로그가 붙인다(읽은 순서)
        int32           _arrFaceTile[kVoxelFaceCount]{}; ///<`tile` 하나 또는 `top` · `bottom` · `side` 셋을 손으로 읽는다
        // 면 타일 속성 넷은 서로 배타라(`tile` 하나 또는 나머지 셋) 카탈로그가 손으로 읽어 `_arrFaceTile` 에 편다. 아래 칸은 그 속성 이름의 선언이다.
        PROPERTY( HandRead )
        int32 _tile{ 0 };
        PROPERTY( HandRead )
        int32 _top{ 0 };
        PROPERTY( HandRead )
        int32 _bottom{ 0 };
        PROPERTY( HandRead )
        int32 _side{ 0 };
        PROPERTY()
        SRGBColor _color{ 1.0f, 1.0f, 1.0f, 1.0f }; ///< `r,g,b,a` 네 성분을 모두 적는다
        PROPERTY( Min = 0.0 )
        float32 _hardness{ 0.5f }; ///< 맨손으로 부수는 데 걸리는 시간(초)
        PROPERTY()
        bool _bSolid{ true }; ///< 몸이 통과하지 못한다
        PROPERTY()
        bool _bOpaque{ true }; ///< 이웃 면을 가린다
        PROPERTY()
        bool _bBreakable{ true };
        PROPERTY()
        bool _bFalls{ false }; ///< 아래가 비면(공기 · 물) 떨어진다(모래)
        PROPERTY( Name = "drop" )
        hashed_string _dropID{}; ///< 부수면 얻는 블록 id(`drop`). 비면 자기 자신이다. 같은 카탈로그의 블록이어야 한다(참조 표가 본다)
        PROPERTY( Min = 0, Max = 15 )
        int32 _light{ 0 }; ///< 블록이 내는 광량(`light`, 횃불 14)
        PROPERTY()
        VoxelSignalRole _signal{ VoxelSignalRole::None }; ///< 신호 회로에서 맡는 일(`signal`)
        PROPERTY( Name = "tool" )
        hashed_string _tool{}; ///< 빨리 캐는 도구의 아이템 분류(`Pickaxe`). 비면 어느 도구도 빠르지 않다
        PROPERTY( Name = "tier", Min = 0 )
        int32 _toolTier{ 0 }; ///< 얻으려면 필요한 도구 등급(`tier`). 0 이면 맨손으로도 얻는다
        PROPERTY( Name = "station" )
        hashed_string _station{}; ///< 우클릭하면 여는 작업대 이름(레시피의 `station`)
    };
} // namespace sw

namespace sw
{
    /** @brief `<VoxelBlockCatalog>` 루트 속성의 스키마입니다. */
    REFLECT()
    struct VoxelBlockCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _atlasColumns{ 8 };
        PROPERTY( Min = 1 )
        int32 _atlasRows{ 8 };
        PROPERTY( Min = 1 )
        int32 _tileTexels{ 16 }; ///< 아틀라스 타일 한 변의 텍셀 수
    };
} // namespace sw

namespace sw
{
    /**
     * @class VoxelBlockCatalog
     * @brief 블록 카탈로그입니다. 아래 형식의 XML 을 읽습니다.
     *        `<VoxelBlockCatalog atlasColumns="8" atlasRows="8"><Block id="grass" name="Grass" top="0" bottom="2" side="1" hardness="0.6"
     *        color="1,1,1,1" solid="true" opaque="true" breakable="true" drop="dirt"/><Block id="dirt" name="Dirt" tile="2"/></VoxelBlockCatalog>`
     * @details 블록 번호는 읽은 순서대로 1부터 붙으며 최대 255입니다. 면은 `tile` 하나(여섯 면이 같다)로 적거나 `top` · `bottom` · `side` 셋을 모두 적습니다.
     *          둘을 섞거나 셋 중 하나를 빼면 다른 면 값으로 채우지 않고 그 블록을 넣지 않는 오류입니다. 칸 번호는 아틀라스 안이어야 합니다.
     */
    class SW_KIT_API VoxelBlockCatalog : public XMLCatalog<VoxelBlockCatalog>
    {
        friend class XMLCatalog<VoxelBlockCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeKindPath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataKind = "voxelblocks";
        /** @brief 이 데이터 종류입니다(등록은 `VoxelBlockCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 공유 캐시의 종류 이름이 이 정의의 이름이다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makePackData( kDataKind, {} );

        VoxelBlockCatalog();

        /** @brief 블록을 추가하고 번호를 반환합니다. 빈 id · 같은 id 이거나 255개를 넘으면 넣지 않고 까닭을 돌려줍니다(공기 0 으로 대신하지 않는다 — 저장된 번호를 지킨다). 읽기는 그 까닭을 문맥 오류로 적는다. */
        [[nodiscard]] expected<VoxelBlockIndex> addBlock( const VoxelBlockDef& block );

        /** @brief 번호로 찾습니다. 공기이거나 모르는 번호이면 nullptr 입니다. */
        const VoxelBlockDef* findBlock( VoxelBlockIndex index ) const;
        /** @brief 로그에 쓸 블록 이름입니다. 공기이거나 모르는 번호이면 "empty" 입니다. */
        const utf8* getBlockLogName( VoxelBlockIndex index ) const;
        /** @brief id 로 번호를 찾습니다. 모르는 id 이면 비어 있습니다 — 공기(0)로 대신하지 않는다(공기가 맞는 자리는 부르는 쪽이 `value_or( kVoxelAirBlock )` 로 적는다). */
        [[nodiscard]] optional<VoxelBlockIndex> findBlockIndex( const hashed_string& blockID ) const;
        /** @brief 몸이 통과하지 못하는 블록이면 true 입니다. 공기이거나 모르는 번호이면 false 입니다. */
        bool isSolid( VoxelBlockIndex index ) const;
        /** @brief 이웃 면을 가리는 블록이면 true 입니다. */
        bool isOpaque( VoxelBlockIndex index ) const;

        const vector<VoxelBlockDef>& getBlocks() const { return _catalog.getAll(); }
        int32                        getAtlasColumns() const { return _rootDef._atlasColumns; }
        /**
         * @brief 블록 머티리얼의 아틀라스 칸 파라미터(`_atlasGrid` = 열 수, 행 수, 타일 텍셀)가 이 카탈로그와 같은지 봅니다. 카탈로그가 정본이다.
         * @details 메셔는 카탈로그의 열 수로 타일 칸 UV 를 싣고 셰이더는 머티리얼 값으로 푼다 — 둘이 다르면 엉뚱한 타일을 그리므로 맞춰 쓰지 않고 오류로 멈춘다.
         * @return 같으면 true. 다르면 @p materialName 과 두 값을 적은 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool validateAtlasGrid( const float4& atlasGrid, string_view materialName ) const;

    private:
        static constexpr const utf8* kXMLRootName = "VoxelBlockCatalog"; ///< 루트 요소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Block>` 하나를 스키마와 면 칸으로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadBlock( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<VoxelBlockDef> _catalog; ///< 인덱스가 블록 번호 - 1 이다. id 조회는 해시 한 번으로 끝난다
        VoxelBlockCatalogRootDef   _rootDef; ///< 루트 속성(아틀라스 칸) 그대로다
    };

    /**
     * @struct VoxelAtlasGridGate
     * @brief 월드 하나의 블록 머티리얼 아틀라스 칸 검사입니다. 머티리얼이 모두 준비되면 한 번만 견주고 결과를 쥡니다.
     * @details 견주기 전(`Pending`)과 다를 때(`Differs`)는 블록 메시를 그리지 않는다 — 검사 없이 그리는 때가 없고, 오류는 월드당 한 줄이다.
     */
    struct SW_KIT_API VoxelAtlasGridGate
    {
        ENUM()
        enum class State : uint8
        {
            Pending, ///< 머티리얼이 아직 준비되지 않았다
            Matches,
            Differs
        };

        State _state{ State::Pending };

        /**
         * @brief 견주기 전이고 @p bMaterialsReady 이면 불투명 · 물 머티리얼의 `_atlasGrid`(칸이 없으면 nullptr — 다르다)를 카탈로그와 견줍니다. 처음 다른 칸에서 멈춰 오류는 한 줄이다.
         * @return 블록 메시를 그려도 되면(같다고 견주었으면) true 입니다.
         */
        bool update( const VoxelBlockCatalog& catalog, bool bMaterialsReady, const float4* pOpaqueGrid, const float4* pWaterGrid, string_view materialName );
        bool canDraw() const { return _state == State::Matches; }
        bool isPending() const { return _state == State::Pending; }
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<VoxelBlockCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, VoxelBlockCatalog );
} // namespace sw
