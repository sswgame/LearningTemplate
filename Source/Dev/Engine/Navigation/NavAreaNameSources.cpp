/**
 * @file NavAreaNameSources.cpp
 * @brief 내비게이션 영역(`navmeshsettings.xml` 의 `NavAreaDef`)을 이름 칸 출처(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 표는 `EngineDefaultAssets::_navMeshSettings` 를 한 번 읽은 것이다(`SceneNavigationSubsystem::getSettings` 와 같은 파일). 런타임 영역 번호(`findAreaIndex`)가 닿는 앞 `kMaxAreaCount` 개만 낸다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Reflection/PropertyNameSource.h"

#include "Engine/Navigation/NavMeshSettings.h"
#include "Engine/Navigation/NavPath.h"

namespace sw
{
    namespace
    {
        struct NavAreaNameSourceInternal
        {
            static void collectNames( vector<hashed_string>& outListName )
            {
                outListName.clear();
                const vector<NavAreaDef>& listArea = NavMeshSettings::getDefault()._listArea;
                for ( size_t index = 0; index < listArea.size() && index < NavigationConstant::kMaxAreaCount; ++index )
                {
                    outListName.push_back( listArea[index]._name );
                }
            }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, NavArea, "NavArea", "navigation areas (navmeshsettings.xml)",
                        "it bakes as plain ground", ::sw::PropertyNameEmpty::Allowed, &::sw::NavAreaNameSourceInternal::collectNames ); // 빈 영역은 오브젝트의 영역을 그대로 둔다
