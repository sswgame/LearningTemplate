/**
 * @file AdminKitConfig.h
 * @brief GM 키트의 서버 설정입니다(`_mapKit` 의 `admin` 객체).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 레코드가 없을 때만 넣는 첫 관리자 하나입니다. */
    REFLECT()
    struct AdminSeedEntry
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1 )
        int64 _accountID{ 0 };
        PROPERTY( Required )
        AdminRole _role{ AdminRole::None };
    };

    /** @brief GM 키트의 서버 설정입니다. */
    REFLECT()
    struct AdminKitConfig
    {
        REFLECT_BODY();
        PROPERTY()
        vector<AdminSeedEntry> _listSeedAdmin{};
        /** @brief 등급마다의 상한과 명령별 가장 낮은 등급입니다(권한 표 — 값은 데이터, 서비스가 그대로 쓴다). */
        PROPERTY( Required )
        AdminRoleLimit _roleLimit{};
    };
} // namespace sw
