/**
 * @file RTSTestWorld.h
 * @brief RTS 키트 테스트가 함께 쓰는 유닛 카탈로그 만들기와 월드 돌리기입니다(Test 폴더라 배포에 없다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"

namespace sw::test
{
    struct RTSTestWorld
    {
        /**
         * @brief 테스트 공통 규칙 줄(`<Rules>`)에 유닛 줄 @p pUnitXML 을 붙여 카탈로그를 읽습니다.
         * @param pResources 규칙의 자원 목록
         * @param pExtraRules 규칙 줄에 더 적을 칸(`veteranKills="2"` 처럼)
         */
        [[nodiscard]] static bool loadUnits( RTSCatalog& outCatalog, const utf8* pUnitXML, const utf8* pResources = "Minerals,Gas", const utf8* pExtraRules = "" )
        {
            StringBuilder<> xml;
            xml.append( R"(<RTSCatalog supplyMax="200"><Rules fixedStep="0.05" minimumDamage="0.5" repathInterval="0.5" visionInterval="0.25" interactSlack="0.35" resourceSearchRadius="8" constructionStartRatio="0.1" )" );
            xml.append( R"(underAttackCooldown="10" autoTargetLeashScale="1.5" productionQueueMax="5" flowFieldGroupSize="6" bucketSize="4" resources=")" );
            xml.append( pResources );
            xml.append( "\" " );
            xml.append( pExtraRules );
            xml.append( "/>" );
            xml.append( pUnitXML );
            xml.append( "</RTSCatalog>" );
            return outCatalog.loadFromDetachedText( xml.view(), "RTSTestWorld" );
        }

        /** @brief 월드를 배속 1 로 @p tickCount 프레임(@p frameTime 씩, 기본 30 fps) 돌립니다. */
        static void runTicks( RTSSimulation& world, int32 tickCount, GameSeconds frameTime = GameSeconds{ 1.0f / 30.0f } )
        {
            for ( int32 tick = 0; tick < tickCount; ++tick )
            {
                (void)world.update( frameTime, 1.0f );
            }
        }
    };
} // namespace sw::test
