/**
 * @file WesternEncounter.h
 * @brief 길목의 매복 하나입니다. 누가 몇이나 서는지는 구성 표(`SpawnTable`, `*.spawns.xml`)가 정해 스폰 감독(`SpawnDirector`)이 내고, 습격자 한 종류의 수치는 `WesternCatalog` 의 `<Raider>` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class WesternCatalog;

    /**
     * @class WesternEncounter
     * @brief 터진 매복에서 구성 표가 내는 습격자를 세우고, 선 습격자가 주는 피해와 쓰러뜨린 값을 셉니다. 씬을 모릅니다(자리 · 몸은 디렉터 `WesternGameModeComponent` 가 다룬다).
     * @details 터지기 전에는 시간이 흐르지 않는다 — 디렉터가 기수가 다가온 뒤부터 `update` 를 부른다. 구성이 데이터라 같은 코드로 길목마다 다른 무리를 세운다(레드 데드 리뎀션 2 의 길목 매복, 기억에 의존한 비교).
     *          표와 카탈로그는 빌린다(매복보다 오래 산다). 상태는 감독의 것뿐이다 — 선 습격자의 종류는 감독의 살아 있는 목록이 든다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API WesternEncounter
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 구성 표 @p table 과 씨앗으로 엽니다. 표의 항목 가운데 @p catalog 의 `<Raider>` 가 아닌 것이 있으면 오류를 남기고 nullopt 입니다. */
        [[nodiscard]] static optional<WesternEncounter> make( const WesternCatalog& catalog, const SpawnTable& table, uint32 seed );

        /** @brief 시간을 흘려 표가 내는 습격자를 세우고, 선 습격자가 이 프레임에 주는 피해(체력 코어)를 반환합니다. 처음 부르면 매복이 터집니다. */
        float32 update( GameSeconds frameTime );
        /** @brief 가장 먼저 선 습격자 하나를 쓰러뜨리고 그 값(카탈로그 통화)을 반환합니다. 선 습격자가 없으면 nullopt 입니다. */
        optional<int32> defeatOne();

        /** @brief 매복이 터졌는지입니다(시간이 한 번이라도 흘렀다). */
        bool  isTriggered() const { return _director.getTime() > 0.0f; }
        int32 getAliveCount() const { return _director.getTotalAliveCount(); }

        /** @brief 감독의 상태(선 습격자 · 예산 · 시간 · 난수)를 씁니다. 표와 카탈로그는 싣지 않습니다. */
        SW_DECLARE_STATE_IO();

    private:
        WesternEncounter( const WesternCatalog& catalog, const SpawnTable& table, uint32 seed );

    private:
        SpawnDirector         _director;
        const WesternCatalog* _pCatalog;
        const SpawnTable*     _pTable;
    };
} // namespace sw
