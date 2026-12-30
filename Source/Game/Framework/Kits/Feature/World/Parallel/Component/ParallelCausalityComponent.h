/**
 * @file ParallelCausalityComponent.h
 * @brief 한 세계의 일이 맞은편 세계에 남기는 인과 하나입니다. 짝(원인 · 결과 오브젝트)과 규칙은 씬 데이터입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 원인 오브젝트의 켜짐이 결과 오브젝트의 켜짐을 정하는 방식입니다. */
    ENUM()
    enum class ParallelActiveRule : uint8
    {
        None,     ///< 켜짐은 건드리지 않습니다.
        Same,     ///< 원인이 있으면 결과도 있습니다(과거의 벽을 없애면 지금의 벽도 없다).
        Opposite, ///< 원인이 없으면 결과가 있습니다(과거의 기둥을 없애면 지금 무너진 다리가 놓인다).
    };

    /**
     * @class ParallelCausalityComponent
     * @brief `_source` 를 보고 `_echo` 를 맞춥니다. 늘 켜 두는 오브젝트에 붙입니다(꺼진 오브젝트는 틱하지 않는다).
     * @details 원인 오브젝트가 지워졌거나 꺼졌으면 "없음"입니다.
     */
    REFLECT( Category = "Parallel", DisplayName = "Parallel Echo", Tooltip = "Applies what happens to the source object to its echo in the other world" )
    class SW_KIT_API ParallelCausalityComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ParallelCausalityComponent );

        explicit ParallelCausalityComponent( GameObject& owner );
        ~ParallelCausalityComponent() override = default;

        /** @brief 지금 원인에 결과를 맞춥니다. 프레임 시스템이 부릅니다(게임 스레드, 틱 밖). */
        void synchronize( GameObjectManager& manager );

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        PROPERTY( Required, Category = "Parallel", DisplayName = "Source" )
        GameObjectHandle _source{};
        PROPERTY( Required, Category = "Parallel", DisplayName = "Echo" )
        GameObjectHandle _echo{};
        PROPERTY( Category = "Parallel", DisplayName = "Active Rule" )
        ParallelActiveRule _activeRule{ ParallelActiveRule::None };
        PROPERTY( Category = "Parallel", DisplayName = "Mirror Position", Tooltip = "The echo follows the source, keeping the authored offset" )
        bool _bMirrorPosition{ false }; // NOLINT(sw-bool-flag): 리플렉션 칸이라 주소를 쓴다
        PROPERTY( NoSave, ReadOnly, Category = "Parallel", DisplayName = "Echo Active", Tooltip = "Runtime" )
        bool _bEchoActive{ false }; // NOLINT(sw-bool-flag): 리플렉션 칸이라 주소를 쓴다
        PROPERTY( RuntimeState, Category = "Parallel", DisplayName = "Offset Captured", Tooltip = "Runtime" )
        bool _bCaptured{ false }; // NOLINT(sw-bool-flag): 리플렉션 칸이라 주소를 쓴다
        PROPERTY( RuntimeState, Category = "Parallel", DisplayName = "Offset", Tooltip = "Runtime, echo minus source at the start" )
        float3 _offset{};
    };
} // namespace sw
