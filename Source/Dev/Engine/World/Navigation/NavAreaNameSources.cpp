/**
 * @file NavAreaNameSources.cpp
 * @brief 내비게이션 영역(`nav_mesh_settings.xml` 의 `NavAreaDef`)을 이름 칸 출처(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 표는 `EngineDefaultAssets::_navMeshSettings` 를 한 번 읽은 것이다(`SceneNavigationSubsystem::getSettings` 와 같은 파일). 런타임 영역 번호(`findAreaIndex`)가 닿는 앞 `kMaxAreaCount` 개만 낸다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Data/Reflection/PropertyNameSource.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/NavPath.h"

namespace sw
{
    namespace
    {
        struct NavAreaNameSourcesInternal
        {
            static void collectNames( vector<hashed_string>& outListName )
            {
                PropertyNameSource::collectDefNames( NavMeshSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listArea, outListName, NavigationConstant::kMaxAreaCount );
            }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceAutoRegister, NavArea, "NavArea", "navigation areas (nav_mesh_settings.xml)",
                        "it bakes as plain ground", ::sw::PropertyNameEmpty::Allowed, &::sw::NavAreaNameSourcesInternal::collectNames ); // 빈 영역은 오브젝트의 영역을 그대로 둔다
