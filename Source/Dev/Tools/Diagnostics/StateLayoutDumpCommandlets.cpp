#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/DevToolsArguments.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Format/DurableRecordType.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /**
         * @brief `--write-state-layouts=<파일>`: 상태 칸(`PROPERTY( RuntimeState )`)이 있는 타입(`states`)과 영속 레코드 형식(`records`, `DurableRecordType`)마다
         *        판(`REFLECT( Version )`)과 칸 배치 글을 JSON 으로 쓴다. 레코드는 NoSave 가 아닌 칸 전부다(A 가 싣는 칸).
         * @details `py -3 -m Scripts serialization-compat-check` 가 출시 스냅숏과 견준다 — 배치를 바꾸고 판을 올리지 않은 것을 출시 뒤 기계가 잡는다. 글은 읽기가 보는
         *          배치 해시의 정규 글 그대로다(`StateIO::describeReflectedLayout`). 실을 수 없는 칸의 오류는 검증 테스트가 따로 보므로 여기서는 버린다.
         */
        struct StateLayoutDumpCommandletsInternal
        {
            static bool isRequested( const CommandLine& commandLine ) { return commandLine.isTextGiven( DevToolsArguments::kWriteStateLayouts ); }

            static bool run( CommandletRegistration::Context& context )
            {
                AbsolutePath outputPath;
                context._commandLine.overrideIfGiven( DevToolsArguments::kWriteStateLayouts, outputPath );
                JSONDocument      document;
                const JSONValue   root = document.makeObject();
                ValidationContext ignored;
                // 칸 핸들은 부모의 다음 칸을 더하면 무효가 된다(ordered_map 은 vector 라 옮긴다) — 한 칸을 다 채운 뒤 다음 칸을 만든다
                const JSONValue states = root.set( StateLayoutKey::kStates );
                states.setObject();
                engine::EngineScopeUtil::getSubsystem<TypeRegistry>().forEachType( [&ignored, &states]( const TypeInfo& type )
                {
                    const string layout = StateIO::describeReflectedLayout( type, true, ignored );
                    if ( layout.empty() )
                        return;
                    const JSONValue entry = states.set( type._fullyQualifiedName.view() );
                    entry.setObject();
                    entry.set( StateLayoutKey::kVersion ).setUint( type._metadata->getVersion() );
                    entry.set( StateLayoutKey::kLayout ).setString( layout );
                } );
                const JSONValue records = root.set( StateLayoutKey::kRecords );
                records.setObject();
                DurableRecordType::forEach( [&ignored, &records]( const TypeInfo& type )
                {
                    const string    layout = StateIO::describeReflectedLayout( type, false, ignored );
                    const JSONValue entry  = records.set( type._fullyQualifiedName.view() ); // 모듈 둘이 같은 형식을 올리면 같은 칸을 덮는다
                    entry.setObject();
                    entry.set( StateLayoutKey::kVersion ).setUint( type._metadata->getVersion() );
                    entry.set( StateLayoutKey::kLayout ).setString( layout );
                } );
                return document.saveToFile( outputPath, 4 );
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( CommandletRegistration, stateLayouts, "StateLayouts", CommandletPriority::kStateLayouts, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &StateLayoutDumpCommandletsInternal::isRequested, &StateLayoutDumpCommandletsInternal::run );
} // namespace sw
