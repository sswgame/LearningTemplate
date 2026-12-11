#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Scene/SceneSubsystem.h"

// 견본 개발 기능 — 개발 기능 DLL 이 런타임에 붙는 세 갈래(개발 명령 · 관찰자 · 데코레이터)를 하나씩 쓴다.
// 리로드 시나리오(`engine/automation/devfeaturereload.scenario.xml`)가 `module.reload` 앞뒤로 다시 붙는지 본다.
namespace sw
{
    namespace
    {
        /** @brief 시험 칸(`IDevFeatureProbe`)을 한 겹 감쌉니다. 코드가 이 DLL 에 있어 DLL 이 내려가기 전에 칸이 지운다(`DecoratorSlot`). */
        class SampleProbeLayer final : public IDevFeatureProbe
        {
        public:
            explicit SampleProbeLayer( const IDevFeatureProbe& inner )
                : _pInner{ &inner }
            {
            }

            uint32 getLayerCount() const override { return _pInner->getLayerCount() + 1; }

        private:
            const IDevFeatureProbe* _pInner;
        };

        /** @brief 견본 기능의 붙이기와 개발 명령입니다. 상태는 두지 않는다 — 붙인 것은 묶음(`DevFeatureLease`)이 쥔다. */
        struct SampleDevFeature
        {
            static bool attach( DevFeatureLease& lease )
            {
                DevFeatureRegistrySubsystem* const pRegistry = engine::findSubsystem<DevFeatureRegistrySubsystem>();
                SceneSubsystem* const              pScene    = engine::findSubsystem<SceneSubsystem>();
                if ( pRegistry == nullptr || pScene == nullptr )
                {
                    SW_LOG_ERROR_ID( "SampleDevFeature.ServiceMissing", "The sample dev feature needs the dev feature registry and the scene subsystem" );
                    return false;
                }
                lease.hold( pScene->onSceneObjectsInvalidated().add( SW_DELEGATE_LAMBDA( Delegate<void()>, []()
                { SW_LOG_INFO_ID( "SampleDevFeature.SceneObjectsInvalidated", "Sample dev feature: scene objects were invalidated" ); } ) ) );
                lease.hold( pRegistry->getProbeSlot().add( SW_DELEGATE_LAMBDA( DecoratorSlot<IDevFeatureProbe>::MakeDelegate, []( IDevFeatureProbe& inner )
                { return unique_ptr<IDevFeatureProbe>{ make_unique<SampleProbeLayer>( inner ) }; } ) ) );
                return true;
            }

            /** @brief `devfeature.sample` — 시험 칸의 겹 수와 붙은 기능이 쥔 토큰 수를 답합니다(명령이 리로드 뒤에도 붙어 있는지 시나리오가 부른다). */
            static DevCommandResult runSample( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                const DevFeatureRegistrySubsystem* const pRegistry = engine::findSubsystem<DevFeatureRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "no dev feature registry" );
                utf8 arrReply[constant::buffer::kMax256];
                formatTruncated( arrReply, sizeof( arrReply ), "probe layers %#, held tokens %#", pRegistry->getProbeLayerCount(), pRegistry->getHeldTokenCount() );
                return DevCommandReply::ok( string( arrReply ) );
            }
        };
    } // namespace

    SW_DEV_FEATURE( Sample, &SampleDevFeature::attach );
    SW_DEV_COMMAND( SampleDevFeature, "devfeature.sample", "devfeature.sample", "Report what the sample dev feature attached (probe layers, held tokens)", &SampleDevFeature::runSample );
} // namespace sw
