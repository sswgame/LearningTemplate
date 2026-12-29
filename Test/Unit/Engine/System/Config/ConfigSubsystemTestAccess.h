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
        static constexpr const utf8* kReadSectionText = "readSectionText";

        template <typename T>
        static bool loadConfig( ConfigSubsystem& self, const string& filePath )
        {
            return self.loadHostConfig<T>( ConfigSource::makeFromDisk( filePath ) ) != nullptr;
        }
        /** @brief 구운 출처의 길로 글 하나를 읽어 등록합니다. */
        template <typename T>
        static bool loadConfigText( ConfigSubsystem& self, const string& jsonString )
        {
            return self.loadHostConfig<T>( ConfigSource::makeFromBaked( jsonString.c_str() ) ) != nullptr;
        }
        static uint32 getReloadableCount( const ConfigSubsystem& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<unordered_map<uint32, ConfigSubsystem::HotReloadType>>( self, kMapSourceField ).size() ); }
        static EngineConfig* loadEngineConfig( ConfigSubsystem& self, const ConfigSource& source ) { return test::ReflectedMethod<EngineConfig*( const ConfigSource& )>::call( self, kLoadEngineConfig, source ); }
        static bool          applyRenderQuality( ConfigSubsystem& self, const string& tierName ) { return test::ReflectedMethod<bool( const string& )>::call( self, kApplyRenderQuality, tierName ); }
        static expected<string> readSectionText( const DiskPath& path, const utf8* pPathLabel, const utf8* pSection ) { return test::ReflectedMethod<expected<string>( const DiskPath&, const utf8*, const utf8* )>::callStatic<ConfigSubsystem>( kReadSectionText, path, pPathLabel, pSection ); }
    };
} // namespace sw
