#include "pch.h"

#include "Engine/Navigation/Scene/NavAreaNameValidation.h"

#include "Core/Container/string.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Navigation/NavMeshSettings.h"
#include "Engine/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct NavAreaNameValidationInternal
        {
            /** @brief `SceneNavigationSubsystem::getSettings` 와 같은 파일을 읽습니다. 못 읽으면 기본 표입니다. */
            static NavMeshSettings loadSettingsFromFile()
            {
                NavMeshSettings settings;
                const AssetID   settingsID{ engine::getSubsystem<EngineDefaultAssets>()._navMeshSettings.get() };
                if ( AssetIO::hasAsset( settingsID ) == false || settings.loadFromAsset( settingsID ) == false )
                    settings = NavMeshSettings{}; // 코드가 표를 채우지 않는다 - 빈 표면 모든 영역 이름이 오류로 보인다
                return settings;
            }

            /** @brief 내비 표 — 파일을 한 번(스레드 안전하게) 읽은 것입니다. */
            static const NavMeshSettings& getSettings()
            {
                static const NavMeshSettings s_settings = loadSettingsFromFile();
                return s_settings;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void NavAreaNameValidation::validate( ValidationContext& context, const utf8* pFieldName, const hashed_string& name )
    {
        if ( name.empty() == false && NavAreaNameValidationInternal::getSettings().findAreaIndex( name ).has_value() == false )
        {
            fixed_string<constant::buffer::kMax512> message;
            formatstring( message.data(), message.capacity(), "%# names '%#', which is not in the navigation areas (navmeshsettings.xml) - it bakes as plain ground", pFieldName, name.c_str() );
            context.addError( message );
        }
    }
} // namespace sw
