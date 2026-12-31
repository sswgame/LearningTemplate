/**
 * @file FarmField.h
 * @brief 밭을 구현합니다. 타일마다 갈기, 물, 작물, 자람을 가지고, 하루가 넘어갈 때 자람, 시듦, 비를 처리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class CropCatalog;
    class ItemCatalog;
    class Wallet;

    /**
     * @class FarmShippingBin
     * @brief 출하함입니다. 넣은 것은 하루 끝에 카탈로그 가격으로 팔립니다. 가방과 지갑은 빌려 씁니다(`Inventory&`, `Wallet&`).
     * @details 담긴 것은 가방에서 꺼낸 조각 그대로다(`InventorySlot` — 경매 · 택배 · 노점이 맡은 물건과 같은 꼴). id 와 수만 적으면 묶음의 품질이 사라져 품질별 값을 매길 수 없다.
     *          조각은 합치지 않고 넣은 차례로 둔다(합치면 수가 int32 를 넘는다).
     */
    REFLECT( DevReflect )
    class SW_KIT_API FarmShippingBin
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "FSHP" };

        /** @brief @p inoutBag 에서 꺼내 출하함에 넣습니다(품질째). 가방에 모자라면 아무것도 바꾸지 않고 false 를 반환합니다. */
        [[nodiscard]] bool shipItem( Inventory& inoutBag, const hashed_string& itemID, int32 count );
        /** @brief 가방을 거치지 않고 출하함에 넣습니다(밭에서 바로 거둔 것). 개수가 0 이하이거나 품질이 음수면 넣지 않는다. */
        void addItem( const hashed_string& itemID, int32 count, int32 quality = 0 );
        /** @brief 든 것의 수입니다(합이 int32 를 넘으면 상한에서 멈춘다). */
        int32 getShippedItemCount() const;
        /**
         * @brief 하루 끝에 정산합니다. @p pGoods 에 있는 물건은 그 `value`, 나머지는 작물 카탈로그 가격으로 팔아 카탈로그의 통화로 @p inoutWallet 에 더하고 비운 뒤, 번 돈을 반환합니다(가격을 모르는 아이템은 0 으로 팝니다).
         * @details 값은 묶음의 품질마다 `CropCatalog::findSellPercent` 를 곱한다(물건은 정의의 품질 하한까지 본 `ItemDef::computeQuality`).
         */
        int64 settleShipping( const CropCatalog& catalog, Wallet& inoutWallet, const ItemCatalog* pGoods = nullptr );

        /** @brief 출하함에 든 조각을 씁니다(핫 리로드와 세이브용, `Inventory::serializeSlot`). 통화는 카탈로그의 것이라 담지 않습니다. 빈 조각이 실려 있으면 거절합니다. */
        SW_DECLARE_STATE_IO();

    private:
        vector<InventorySlot> _listPiece{};
    };

    struct CropDef;

    class Archive;
    class CropCatalog;

    /** @brief 밭 타일 하나에 무언가를 하려다 어떻게 됐는지 나타냅니다. UI 가 이유를 띄우고 테스트가 읽습니다. */
    ENUM()
    enum class FarmActionResult : uint8
    {
        Done = 0,       ///< 했다
        OutOfBounds,    ///< 밭 밖이다
        NotTilled,      ///< 갈지 않은 땅이다(물 주기와 심기)
        AlreadyTilled,  ///< 이미 갈았다(갈기)
        AlreadyWatered, ///< 오늘 이미 물을 줬다
        Occupied,       ///< 작물이 있다(갈기와 심기)
        NoCrop,         ///< 작물이 없다(거두기)
        NotReady,       ///< 아직 덜 자랐다(거두기)
        UnknownSeed,    ///< 카탈로그에 없는 씨앗이다
        OutOfSeason,    ///< 지금 계절에 자라지 않는 씨앗이다
        BagFull,        ///< 거둔 것을 다 담을 자리가 가방에 없다(거두기)
    };

    /** @brief 흙 모습입니다. 밭 뷰 둘(`FarmFieldViewComponent` · `FarmPlotViewComponent`)이 같은 판정(`FarmField::Tile::getSoilState`)을 쓴다. */
    ENUM()
    enum class FarmSoilState : uint8
    {
        Grass = 0, ///< 갈지 않았다
        Tilled,    ///< 갈았다
        Watered,   ///< 갈고 오늘 물을 받았다
        Count,
    };

    /**
     * @class FarmField
     * @brief 가로 x 세로 타일의 밭입니다. 행동은 타일 좌표로 하고 결과는 `FarmActionResult` 입니다.
     * @details 하루 넘김(`advanceDay`)의 규칙은 하베스트 문과 같다.
     *          1. 어제 물을 받은 작물만 하루 자란다. 자란 날이 `_growthDays` 에 닿으면 거둘 수 있다.
     *          2. 새 계절에 자라지 않는 작물은 시든다(거두면 아무것도 없이 치워진다).
     *          3. 물은 매일 마른다. 비 오는 날은 갈아 둔 타일이 모두 물을 받은 채로 시작한다.
     *          카탈로그는 빌려 쓰므로 밭보다 오래 살아야 한다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API FarmField
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 밭 타일 하나입니다. */
        REFLECT( DevReflect )
        struct Tile
        {
            REFLECT_BODY( DevReflect );
            hashed_string _cropID{};    ///< 비어 있으면 작물이 없다
            int32         _growth{ 0 }; ///< 물을 받고 지난 날 수
            uint8         _bTilled{ SW_FALSE };
            uint8         _bWatered{ SW_FALSE };  ///< 오늘 물을 받았다(비 포함)
            uint8         _bReady{ SW_FALSE };    ///< 거둘 수 있다
            uint8         _bWithered{ SW_FALSE }; ///< 계절이 지나 시들었다(거두면 치워진다)
            uint8         _dryDays{ 0 };          ///< 자라는 동안 물을 받지 못하고 넘긴 날 수(`CropCatalog::findHarvestQuality`). `kMaxDryDays` 에서 멈춘다

            static constexpr uint8 kMaxDryDays = 0xFF;

            bool          hasCrop() const { return _cropID.empty() == false; }
            FarmSoilState getSoilState() const
            {
                if ( _bTilled == SW_FALSE )
                    return FarmSoilState::Grass;
                return _bWatered != SW_FALSE ? FarmSoilState::Watered : FarmSoilState::Tilled;
            }
            /** @brief 작물을 치웁니다(갈아 둔 흙 · 물은 그대로). */
            void clearCrop()
            {
                _cropID    = hashed_string{};
                _growth    = 0;
                _bReady    = SW_FALSE;
                _bWithered = SW_FALSE;
                _dryDays   = 0;
            }
        };

        static constexpr StateFormatDesc kStateFormat{ "FFLD" };

        /** @brief 크기를 정하고 모든 타일을 갈지 않은 빈 땅으로 둡니다(음수 크기는 타일 0 개). */
        FarmField( int32 width, int32 height, const CropCatalog& catalog );
        /**
         * @brief 공유 땅을 빌립니다. 밭은 위치가 정해진 땅이라 밭 전체(막힘 아님)를 한 번에 얻으며, 밭 타일 (0, 0) 이 땅 셀 @p origin 에 해당합니다.
         * @return 땅의 그 위치에 남의 셀이 있으면 false 이며 땅을 묶지 않는다(밭은 단독으로 동작한다).
         */
        [[nodiscard]] bool claimLand( LandRegistry& land, const int2& origin );

        FarmActionResult till( int32 x, int32 y );
        FarmActionResult water( int32 x, int32 y );
        /** @brief 스프링클러 하나가 주는 물입니다 — @p cell 의 상하좌우 네 칸 가운데 갈아 둔 마른 칸에 물을 줍니다(하베스트 문 · 스타듀 밸리의 기본 스프링클러). */
        void             waterAround( const int2& cell );
        FarmActionResult plant( int32 x, int32 y, const hashed_string& seedItem, const hashed_string& season );
        /**
         * @brief 거둡니다. 다 자랐으면 @p outProduceItem 과 @p outCount 에 받은 것을 적습니다. 시든 작물은 치우고 `Done` 을 반환하지만 받는 것은 없습니다(개수 0).
         * @details 다시 자라는 작물은 남고, `_regrowDays` 만큼 다시 자라야 한다.
         * @param pBag 거둔 것을 담을 가방입니다. 다 담을 자리가 없으면 작물을 밭에 두고 `BagFull` 입니다(넣는 것은 부르는 쪽). 가방에 담지 않으면 nullptr 입니다.
         *             자리는 `computeHarvestQuality` 의 품질로 봅니다.
         */
        FarmActionResult harvest( int32 x, int32 y, hashed_string& outProduceItem, int32& outCount, const Inventory* pBag = nullptr );
        /** @brief 그 타일을 지금 거두면 받을 품질입니다(거른 날 수와 카탈로그의 `<HarvestQuality>`). 거둘 것이 없으면 0 입니다. 거두면 타일이 비므로 `harvest` 앞에 읽습니다. */
        int32 computeHarvestQuality( int32 x, int32 y ) const;
        /** @brief 하루를 넘깁니다. 자람, 시듦(새 계절 @p newSeason 은 시계의 계절 이름), 물 마름과 비(@p bRain) 순서로 처리합니다. */
        void advanceDay( const hashed_string& newSeason, bool bRain );

        /** @brief 타일을 반환합니다. 밖이면 nullptr 입니다. */
        const Tile* findTile( int32 x, int32 y ) const;
        int32       getWidth() const { return _topology._width; }
        int32       getHeight() const { return _topology._height; }
        /** @brief 밭의 타일 격자를 반환합니다. 타일 번호와 좌표는 이것으로 바꾸고 `index % 너비` 를 손으로 적지 않습니다. */
        const GridTopology& getTopology() const { return _topology; }
        /** @brief 간 타일 수를 반환합니다. */
        uint32 getTilledCount() const;
        /** @brief 오늘 물을 받은 타일 수를 반환합니다. */
        uint32 getWateredCount() const;
        /** @brief 작물이 있는 타일 수를 반환합니다(시든 것 포함). */
        uint32 getCropCount() const;
        /** @brief 거둘 수 있는 타일 수를 반환합니다. */
        uint32 getReadyCount() const;
        /** @brief 타일의 작물이 다 자라기까지의 비율(0..1)을 반환합니다. 작물이 없으면 0 입니다. */
        float32 computeGrowthRatio( int32 x, int32 y ) const;

        /**
         * @brief 타일마다 작물, 자람, 상태를 씁니다(핫 리로드와 세이브용).
         *        `writeState` 가 쓴 바이트로 타일을 복원합니다. 밭 크기가 다르거나, 카탈로그에 없는 작물, 규칙으로 나올 수 없는 타일이 있거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다(카탈로그는 생성자에서 받은 것을 씁니다).
         */
        SW_DECLARE_STATE_IO();
        /**
         * @brief 밭 구간(`kStateFormat`)을 씁니다. 읽을 때는 @p width x @p height 로 새로 지은 밭에 읽어 다 읽었을 때만 @p inoutField 를 바꿉니다.
         * @details 쓸 때 @p inoutField 가 비어 있으면(열리지 않은 판) 실패를 남긴다. 실패는 아카이브에 남는다.
         */
        static void serializeSection( StateIO& io, optional<FarmField>& inoutField, int32 width, int32 height, const CropCatalog& catalog );

    private:
        static constexpr uint32 kTileStateMinBytes = 10; ///< 칸 하나의 상태 최소 바이트 — 이름(4) + 자람(4) + 깃발(1) + 거른 날(1)
        Tile*                   findTileMutable( int32 x, int32 y );
        /** @brief 읽은 타일이 규칙으로 나올 수 있는 타일인지 반환합니다. 작물은 카탈로그에 있고, 자람은 다 자란 날을 넘지 않습니다. */
        [[nodiscard]] bool isTileValid( const Tile& tile ) const;
        /** @brief 칸 하나(작물 · 자람 · 깃발)를 쓰고 읽습니다. 읽으면 `isTileValid` 로 거릅니다. */
        void           serializeTile( StateIO& io, Tile& tile ) const;
        const CropDef* findCropDef( const Tile& tile ) const;

    private:
        vector<Tile>       _listTile; ///< 타일마다의 상태이다(`_topology` 의 타일 번호)
        const CropCatalog* _pCatalog;
        GridTopology       _topology;
        LandBinding        _land; ///< 빌린 공유 땅(없으면 단독 동작)
    };
} // namespace sw
