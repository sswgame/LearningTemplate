/**
 * @file SortingLayerNameSources.cpp
 * @brief 2D 정렬 레이어(`*.render2d.xml` 의 `<Layer>`)를 이름 칸 출처(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 표는 서비스의 `Render2DSettings` 다. 서비스가 없으면 비어 있지 않은 이름을 검증하지 못하고 멈춘다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Data/Reflection/PropertyNameSource.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettings.h"

namespace sw
{
    namespace
    {
        struct SortingLayerNameSourcesInternal
        {
            static void collectNames( vector<hashed_string>& outListName ) { outListName = engine::EngineScopeUtil::getSubsystem<Render2DSettings>().getSortingLayers(); }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceAutoRegister, SortingLayer, "SortingLayer", "sorting layers (*.render2d.xml)",
                        "it draws in 'Default'", ::sw::PropertyNameEmpty::Error, &::sw::SortingLayerNameSourcesInternal::collectNames );
