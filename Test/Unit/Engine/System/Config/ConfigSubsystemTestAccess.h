/**
 * @file ConfigSubsystemTestAccess.h
 * @brief 테스트가 `ConfigSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ConfigSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ConfigSubsystemTestAccess @brief `ConfigSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ConfigSubsystemTestAccess
    {
        static constexpr const utf8* kMapSourceField = "_mapSource";
        static constexpr const utf8* kLoadEngineConfig = "loadEngineConfig";
        static constexpr const utf8* kApplyRenderQuality = "applyRenderQuality";

        template <typename T>
        static bool loadConfig( ConfigSubsystem& self, const string& filePath )
        {
            return self.loadConfigFile<T>( filePath ) == ReadResult::Read;
        }
        static uint32 getReloadableCount( const ConfigSubsystem& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<unordered_map<uint32, ConfigSubsystem::HotReloadType>>( self, kMapSourceField ).size() ); }
        template <typename T, typename Object, typename... Args>
        static decltype( auto ) loadConfigFile( Object& self, Args&&... args )
        {
            return self.template loadConfigFile<T>( std::forward<Args>( args )... );
        }
        static EngineConfig* loadEngineConfig( ConfigSubsystem& self, const ConfigSource& source ) { return test::ReflectedMethod<EngineConfig*( const ConfigSource& )>::call( self, kLoadEngineConfig, source ); }
        static bool          applyRenderQuality( ConfigSubsystem& self, const string& tierName ) { return test::ReflectedMethod<bool( const string& )>::call( self, kApplyRenderQuality, tierName ); }

        template <typename T, typename Object, typename... Args>
        static decltype( auto ) loadConfigFromDetachedText( Object& self, Args&&... args )
        {
            return self.template loadConfigFromDetachedText<T>( std::forward<Args>( args )... );
        }

        template <typename T, typename Object, typename... Args>
        static decltype( auto ) loadOptionalConfig( Object& self, Args&&... args )
        {
            return self.template loadOptionalConfig<T>( std::forward<Args>( args )... );
        }

        template <typename T, typename... Args>
        static decltype( auto ) readConfigAt( Args&&... args )
        {
            return ConfigSubsystem::readConfigAt<T>( std::forward<Args>( args )... );
        }
    };
} // namespace sw
