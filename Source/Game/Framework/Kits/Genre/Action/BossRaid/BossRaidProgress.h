/**
 * @file BossRaidProgress.h
 * @brief 판을 넘어 남는 것 — 아이템 레벨 · 골드 · 이번 주에 깬 관문입니다. 입장 조건과 주간 보상 제한을 판정합니다.
 * @details 관문 보상(골드 · 아이템 레벨)은 주에 한 번이고, 다시 깨면 보상 없이 끝납니다. 시계는 부르는 쪽이 유닉스 초로 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BossRaidCatalog;

    /** @brief 관문에 들어갈 수 있는지의 답입니다. */
    ENUM()
    enum class BossRaidEntryResult : uint8
    {
        Open = 0,
        ItemLevelTooLow,
        PreviousGateNotCleared,
    };

    /** @brief 공격대의 누적 진행입니다. */
    REFLECT()
    class SW_KIT_API BossRaidProgress
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "BRPG" };

        /** @brief 진행 파일의 바이트입니다. 깨진 바이트 · 음수 값은 거절하고 상태는 그대로입니다. */
        SW_DECLARE_STATE_IO();

        /** @brief 처음 시작하는 진행(데이터의 시작 아이템 레벨, 골드 0)으로 맞춥니다. */
        void reset( const BossRaidCatalog& catalog );
        /** @brief 시각 @p unixSeconds 가 다른 주면 깬 관문을 잊습니다. */
        void advanceTo( const BossRaidCatalog& catalog, int64 unixSeconds );

        BossRaidEntryResult getEntry( const BossRaidCatalog& catalog, int32 gateIndex ) const;
        /** @brief 관문 @p gateIndex 를 깼습니다. 이번 주 첫 클리어라 보상을 주면 true 입니다. */
        bool settleClear( const BossRaidCatalog& catalog, int32 gateIndex );

        bool  isCleared( int32 gateIndex ) const;
        int32 getItemLevel() const { return _itemLevel; }
        int32 getGold() const { return _gold; }

    private:
        PROPERTY( RuntimeState )
        int64 _week{ 0 };
        PROPERTY( RuntimeState )
        int32 _itemLevel{ 0 };
        PROPERTY( RuntimeState )
        int32 _gold{ 0 };
        PROPERTY( RuntimeState )
        uint32 _clearedMask{ 0 }; ///< 이번 주에 깬 관문(비트 = 관문 번호)
    };
} // namespace sw
