/**
 * @file PostProcessValueNameSources.cpp
 * @brief 후처리 값 칸(`PostProcessSettings` 의 속성)을 이름 칸 출처(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 볼륨의 덮어쓰기 목록(`PostProcessVolumeComponent`)이 고른다. 표가 리플렉션 목록이라 값 칸을 더하면 저절로 는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Data/Reflection/PropertyNameSource.h"

#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct PostProcessValueNameSourcesInternal
        {
            static void collectNames( vector<hashed_string>& outListName )
            {
                outListName.clear();
                for ( const PropertyInfo& prop : PostProcessSettings::StaticType()->getProperties() )
                {
                    outListName.push_back( prop._name );
                }
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( PropertyNameSource, PostProcessValue, "PostProcessValue", "post process values (PostProcessSettings)",
                            "the entry overrides nothing", PropertyNameEmpty::Allowed, &PostProcessValueNameSourcesInternal::collectNames );
} // namespace sw
