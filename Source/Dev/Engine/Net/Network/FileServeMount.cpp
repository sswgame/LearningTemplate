/**
 * @file FileServeMount.cpp
 * @brief 기동 창구 `IFileServeMount` 의 구현입니다. `-fileserve=<주소>` 면 팩을 장치 APK 대신 PC 의 Fileserve 서버에서 받아 읽는 소스를 만든다(`py -3 -m Scripts pack-file-server`).
 * @details 평문 전송(`PlainHTTPClient`)이 EngineDev 에 있어 기동(`AndroidMain`)은 엔진 창구만 부른다. 배포는 EngineDev 를 짓지 않아 창구가 없다.
 */
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/ByteRange.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"

#include "Dev/Engine/Net/Network/PlainHTTPClient.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Net/Network/FileServe/FileServeContentSource.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/PlatformConfigOverride.h"

namespace sw
{
    namespace
    {
/** @brief FileServeArgumentList.xxx 한 줄을 상수 하나로 펼칩니다(`-fileserve=<주소>`). 읽는 곳이 이 파일 하나다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) constexpr CommandLineOption k##name{ __VA_ARGS__ };
#include "Dev/Engine/Net/Network/FileServeArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT

        /** @brief 표의 줄 수입니다 — 등록자가 하나뿐이라(아래 `_autoRegister`) 줄을 더하면 이 단언이 진다. */
        constexpr size_t kFileServeArgumentCount = 0
/** @brief FileServeArgumentList.xxx 한 줄을 1 로 셉니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) +1
#include "Dev/Engine/Net/Network/FileServeArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
            ;
        static_assert( kFileServeArgumentCount == 1, "FileServeArgumentList.xxx 는 한 줄이다 - 줄을 더하려면 FileServeOptionRegistration 이 줄마다 등록자를 들게 고친다" );

        /** @brief 장치(Android) 구성에서만 인자를 등록합니다 — 데스크톱은 이 철자를 모르는 인자로 거절한다(스크립트는 이 표를 `AndroidDev` 범위로 읽는다). */
        class FileServeOptionRegistration
        {
        public:
            FileServeOptionRegistration()
            {
                if constexpr ( build::kAndroid )
                {
/** @brief FileServeArgumentList.xxx 한 줄을 등록자 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) _autoRegister.emplace( k##name, valueSample );
#include "Dev/Engine/Net/Network/FileServeArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
                }
            }

        private:
            optional<CommandLineOptionAutoRegister> _autoRegister;
        };

        const FileServeOptionRegistration s_fileServeOptionRegistration{};

        /** @brief 전송과 소스를 함께 쥐는 팩 소스입니다 — 소스가 전송을 참조로 받으므로 둘의 수명을 한 객체로 묶는다. */
        class FileServeDeviceSource final : public IContentFileSource
        {
        public:
            FileServeDeviceSource( const FileServeSettings& settings, const SecureURL& serverURL, const AbsolutePath& mirrorRoot )
                : _client{ settings }
                , _source{ _client, serverURL, ProcessRoots::get()._packs, mirrorRoot }
            {
            }

            AsyncFileHandle open( const DiskPath& path ) const override { return _source.open( path ); }
            bool            isFile( const DiskPath& path ) const override { return _source.isFile( path ); }
            bool            isFolder( const DiskPath& path ) const override { return _source.isFolder( path ); }
            bool            collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override { return _source.collectFiles( folder, outListPath ); }
            bool            readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override { return _source.readFile( path, range, outBytes ); }
            AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const override
            {
                return _source.readAsync( io, path, range, priority, std::move( onComplete ) );
            }

        private:
            PlainHTTPClient        _client; ///< `_source` 보다 먼저 선다(선언 순서)
            FileServeContentSource _source;
        };

        /** @brief `-fileserve` 기동 창구입니다(상태가 없다). */
        class FileServeMount final : public IFileServeMount
        {
        private:
            /** @brief 거울 폴더 이름(앱 폴더 아래)입니다. */
            static constexpr const utf8* kMirrorFolder = "FileServe";

            /**
             * @brief 구운 엔진 설정(`EngineConfig::_fileServe` — 정적 구성은 디스크 Config 가 없다)의 한도를 읽습니다. 못 읽으면 멈춘다.
             * @details 엔진 설정 전체가 아니라 `_fileServe` 하위만 읽는다 — 다른 칸의 오류가 이 개발 전송을 막지 않고, 읽기 비용이 작다.
             */
            static FileServeSettings readSettings()
            {
                string            engineJSON;
                JSONDocument      document;
                FileServeSettings settings;
                bool              bRead = false;
                if ( PlatformConfigOverride::composeBakedEngineConfig( engineJSON ) && document.parse( engineJSON, "EngineConfig.json (baked)" ) )
                {
                    const JSONValue section = document.getRoot().get( "_fileServe" );
                    if ( section.isObject() )
                    {
                        const expected<string> sectionJSON = section.dump();
                        bRead                              = sectionJSON.has_value() && ConfigSubsystem::readConfigJSON( &settings, *FileServeSettings::StaticType(), *sectionJSON, "EngineConfig.json _fileServe (baked)" );
                    }
                }
                if ( bRead == false )
                    reportFatalError( "FileServe: -fileserve needs the baked EngineConfig _fileServe limits (the log above names the key)" );
                if ( settings._maxResponseBodyBytes < FileServeContentSource::kChunkBytes )
                {
                    reportFatalError( "FileServe: EngineConfig _fileServe._maxResponseBodyBytes %# is below the Fileserve chunk (%# bytes)", settings._maxResponseBodyBytes,
                                      FileServeContentSource::kChunkBytes );
                }
                return settings;
            }

        public:
            unique_ptr<IContentFileSource> mount( const int32 argc, utf8* argv[], const AbsolutePath& appDataRoot ) const override
            {
                const optional<string> given = CommandLine::findValueBeforeParse( argc, argv, kFileServe );
                if ( given.has_value() == false )
                    return nullptr;
                const string& baseURL = *given;
                if ( PlainHTTPClient::isServerRootURL( baseURL ) == false )
                    reportFatalError( "FileServe: -fileserve='%#' is not http://<host>:<port> (no path, query or trailing slash, printable ASCII)", baseURL );
                // 평문은 루프백만 받는다(같은 망의 누군가가 팩을 바꿔 넣지 못하게) — 장치는 `adb reverse tcp:1112 tcp:1112` 로 PC 에 닿는다.
                const expected<SecureURL> serverURL = SecureURL::parseFromConfig( baseURL );
                if ( serverURL.has_value() == false )
                    reportFatalError( "FileServe: -fileserve='%#' must be a loopback address (use adb reverse): %#", baseURL, serverURL.error() );
                const AbsolutePath             mirrorRoot = appDataRoot.join( kMirrorFolder );
                unique_ptr<IContentFileSource> pSource    = make_unique<FileServeDeviceSource>( readSettings(), *serverURL, mirrorRoot );
                SW_LOG_INFO_ID( "AndroidMain.FileServeMounted", "Packs come from Fileserve %# (mirror <app data>/%#)", baseURL, kMirrorFolder );
                return pSource;
            }
        };

        const FileServeMount                s_fileServeMount{};
        const IFileServeMount::AutoRegister s_fileServeMountAutoRegister{ &s_fileServeMount };
    } // namespace
} // namespace sw
