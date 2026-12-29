/**
 * @file ConfigSubsystemTestAccess.h
 * @brief 테스트가 `ConfigSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

#if defined( SW_SHIPPING )
    #error "ConfigSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ConfigSubsystemTestAccess @brief `ConfigSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ConfigSubsystemTestAccess
    {
        template <typename T>
        static bool loadConfig( ConfigSubsystem& self, const string& filePath )
        {
            return self.loadConfigFile<T>( filePath ) == ReadResult::Read;
        }
        static uint32 getReloadableCount( const ConfigSubsystem& self ) { return static_cast<uint32>( self._mapSource.size() ); }
        template <typename T, typename Object, typename... Args>
        static decltype( auto ) loadConfigFile( Object& self, Args&&... args )
        {
            return self.template loadConfigFile<T>( std::forward<Args>( args )... );
        }
        static EngineConfig* loadEngineConfig( ConfigSubsystem& self, const ConfigSource& source ) { return self.loadEngineConfig( source ); }
        static bool          applyRenderQuality( ConfigSubsystem& self, const string& tierName ) { return self.applyRenderQuality( tierName ); }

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
