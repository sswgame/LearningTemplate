/**
 * @file RemoteCallFunctionRate.h
 * @brief 원격 함수 하나의 호출률 상한을 게임 데이터에 적는 칸입니다(`RemoteCallServer::Desc::_listFunctionRate`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief `Server` 함수 하나를 연결 하나가 1 초에 부를 수 있는 수입니다(한꺼번에도 그만큼).
     * @details 운영하며 바꾸는 값은 여기(데이터)에 적고, 함수의 뜻에 묶여 바뀌지 않는 값만 `MaxCallsPerSecond` 로 적는다. 한 함수에 둘 다 적으면 서버가 서지 않는다(원천이 하나다).
     */
    REFLECT()
    struct RemoteCallFunctionRate
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Reflected type that declares the Server function" )
        hashed_string _typeName{};
        PROPERTY( Required, Tooltip = "Server function the limit applies to" )
        hashed_string _functionName{};
        PROPERTY( Required, Min = 1, Tooltip = "Calls one connection may make per second (also the most at once)" )
        int32 _maxCallsPerSecond{ 0 };
    };
} // namespace sw
