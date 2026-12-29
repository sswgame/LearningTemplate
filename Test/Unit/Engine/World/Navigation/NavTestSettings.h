/**
 * @file NavTestSettings.h
 * @brief 내비 테스트가 함께 쓰는 설정입니다(Tests 폴더라 배포에 없다).
 * @details 에이전트 종류 "Walker" 하나, 영역 "Walkable" 하나, 기본 에이전트는 Walker 다. 케이스는 받은 값의 칸을 고쳐 쓴다.
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Navigation/NavMeshSettings.h"

namespace sw::test
{
    struct NavTestSettings
    {
        static NavMeshSettings makeSingleAgent()
        {
            NavAgentTypeDef agentType;
            agentType._name = hashed_string{ "Walker" };
            NavAreaDef area;
            area._name = hashed_string{ "Walkable" };
            NavMeshSettings settings;
            settings._listAgentType.push_back( agentType );
            settings._listArea.push_back( area );
            settings._defaultAgentType = agentType._name;
            return settings;
        }
    };
} // namespace sw::test
