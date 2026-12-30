/**
 * @file SortingLayerNameSources.cpp
 * @brief 2D 정렬 레이어(`*.render2d.xml` 의 `<Layer>`)를 이름 칸 출처(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 표는 서비스의 `Render2DSettings` 다. 서비스가 없으면 비어 있지 않은 이름을 검증하지 못하고 멈춘다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Data/Reflection/PropertyNameSource.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettings.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 읽는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kSortingLayerField{};
        template <>
        constexpr PrivateField<&Render2DSettings::_listSortingLayer> kSortingLayerField<struct SortingLayers>{};

        void collectSortingLayerNames( vector<hashed_string>& outListName )
        {
            outListName = kSortingLayerField<SortingLayers>.read( engine::EngineScopeUtil::getSubsystem<Render2DSettings>() );
        }
    } // namespace

    SW_STATIC_REGISTRATION( PropertyNameSource, SortingLayer, "SortingLayer", "sorting layers (*.render2d.xml)",
                            "it draws in 'Default'", PropertyNameEmpty::Error, &collectSortingLayerNames );
} // namespace sw
