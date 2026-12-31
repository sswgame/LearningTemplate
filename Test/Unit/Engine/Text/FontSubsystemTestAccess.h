/**
 * @file FontSubsystemTestAccess.h
 * @brief 테스트가 `FontSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Text/FontSubsystem.h"

#include "Unit/Core/Log/LogOnceKeySetTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "FontSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 폰트 서비스의 경고 기록을 `PROPERTY( Transient )` 개발 구성 칸으로 읽습니다. */
    struct FontSubsystemTestAccess
    {
        static constexpr const utf8* kCatalogField          = "_catalog";
        static constexpr const utf8* kMapMemoryFileField    = "_mapMemoryFile";
        static constexpr const utf8* kInitialize            = "initialize";
        static constexpr const utf8* kInitializeFromCatalog = "initializeFromCatalog";
        static constexpr const utf8* kGetCurrentLanguage    = "getCurrentLanguage";

        static constexpr const utf8* kWarnedOnceField    = "_warnedOnce";
        static constexpr const utf8* kMapOpenedFileField = "_mapOpenedFile";

        static size_t getOpenedFileCount( const FontSubsystem& self ) { return test::ReflectedFieldRead::readReference<unordered_map<string, FontFaceID>>( self, kMapOpenedFileField ).size(); }

        /** @brief 워커가 읽는 글꼴 파일을 기다려 면을 엽니다(프레임이 도는 앱에서는 `UISubsystem::beginUpdate` 가 한다). */
        static void waitPendingReads( FontSubsystem& service )
        {
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().waitLoadTasks( "FontSubsystemTestAccess::waitPendingReads" );
            service.finishPendingReads();
        }

        static const FontCatalogDef& getCatalog( const FontSubsystem& self ) { return test::ReflectedFieldRead::readReference<FontCatalogDef>( self, kCatalogField ); }
        static uint32 getWarnedOnceCount( const sw::FontSubsystem& service ) { return static_cast<uint32>( sw::LogOnceKeySetTestAccess::getCount( sw::test::ReflectedFieldRead::readReference<sw::LogOnce::KeySet>( service, kWarnedOnceField ) ) ); }
        static void   registerMemoryFontFile( FontSubsystem& self, string_view path, vector<uint8> bytes )
        {
            test::ReflectedFieldRead::edit<unordered_map<string, vector<uint8>>>( self, kMapMemoryFileField )[StringUtil::toLower( path )] = std::move( bytes );
        }
        static bool   initialize( FontSubsystem& self, const AssetID& assetID ) { return test::ReflectedMethod<bool( const AssetID& )>::call( self, kInitialize, assetID ); }
        static bool   initializeFromCatalog( FontSubsystem& self, FontCatalogDef catalog ) { return test::ReflectedMethod<bool( FontCatalogDef )>::call( self, kInitializeFromCatalog, catalog ); }
        static string getCurrentLanguage( const FontSubsystem& self ) { return test::ReflectedMethod<string()>::call( self, kGetCurrentLanguage ); }
    };
} // namespace sw
