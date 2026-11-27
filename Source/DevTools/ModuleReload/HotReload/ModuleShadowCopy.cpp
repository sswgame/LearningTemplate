#include "pch.h"

#include "DevTools/ModuleReload/HotReload/ModuleShadowCopy.h"

#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Module/ModuleLibraryUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "DevTools/ModuleReload/HotReload/ModuleLibraryPatch.h"

#include "Engine/Module/EngineABIDigest.h"

namespace sw
{
    namespace
    {
        struct ModuleShadowCopyInternal
        {
            static void tryDeleteFile( const AbsolutePath& path )
            {
                // 아직 매핑된 그림자 사본은 지금 지울 수 없다. 남은 것은 종료의 ModuleShadowCopy::removeCopies, 그다음은 실행 뿌리째 주인 정리가 거둔다.
                (void)FileUtil::tryRemoveFile( path );
            }

            static void copyDebugSymbolsIfPresent( const AbsolutePath& originalModulePath, const AbsolutePath& shadowModulePath )
            {
                // 원본 심볼은 Bin/Symbols 에, 섀도 복사본의 심볼은 그 복사본 옆에 둔다.
                const AbsolutePath originalDebugPath = ModuleShadowCopy::findBuiltDebugSymbolPath( originalModulePath );
                const AbsolutePath shadowDebugPath   = ModuleShadowCopy::getDebugSymbolPath( shadowModulePath );
                if ( originalDebugPath.empty() )
                    return;

                if ( FileUtil::copyFile( originalDebugPath, shadowDebugPath ).has_value() == false )
                    SW_LOG_WARNING_ID( "ModuleHotReloadManager.FailedCopyDebugSymbols", "Failed to copy debug symbols: %#", shadowDebugPath.c_str() );
            }

            /**
             * @brief 섀도 복사본에 세대 이름을 주고(리눅스 SONAME, Windows 파일 이름), 복사본이 부르는 의존 모듈 이름을 그 의존의 지금 이름으로 바꿉니다.
             * @details 로더는 의존을 이름으로 풀고 같은 이름의 라이브러리가 이미 로드돼 있으면 그것을 쓴다. 복사본이 원본 이름을 그대로 가지고 있으면
             *          리눅스는 SONAME 이 같은 먼저 로드된 라이브러리(연쇄 리로드의 prepare 에서는 아직 언로드되지 않은 옛 라이브러리)에 바인딩되고,
             *          Windows 는 원본 DLL 을 한 벌 더 로드한다. 이름을 세대마다 고유하게 하면 이름이 가리키는 라이브러리가 하나뿐이다(`ModuleLibraryPatch`).
             *          그래서 모듈끼리는 지연 로드 없이 일반 import 로 바인딩된다. 첫 호출이 썽크를 지나는 일이 없다.
             * @return Windows 에서 세대 이름을 만들 수 없거나(이름이 너무 짧다), 복사본이 등록된 모듈을 의존 목록에 없이 원본 이름으로 부르면 false 입니다.
             *         리눅스는 늘 true 입니다(SONAME 이 없는 라이브러리는 바꾸지 않는다).
             */
            [[nodiscard]] static bool rewriteLibraryNames( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, vector<uint8>& inoutBytes )
            {
#if defined( SW_PLATFORM_WINDOWS )
                // 로더가 import 를 맞추는 이름은 DLL 파일 이름이다. 복사본에 세대 이름을 주고(파일 이름 — `writeShadowCopy`), 등록된 의존 모듈을 부르는
                // import 를 그 의존의 지금 이름으로 바꾼다. 같은 길이라야 import 표의 문자열을 제자리에서 덮는다.
                if ( inoutLibraryName._original.empty() )
                    inoutLibraryName._original = ModuleLibraryUtil::formatSharedLibraryName( params._moduleName );
                const string generationName = ModuleLibraryPatch::makeGenerationName( inoutLibraryName._original, ++inoutSerials._libraryNameGeneration );
                if ( generationName.empty() )
                {
                    SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleCannotGetSame", "Module %# cannot get a same-length generation name for its shadow copy (the name needs at least five characters before .dll)",
                                     params._moduleName );
                    return false;
                }
                inoutLibraryName._current = generationName;

                vector<string> listImportName;
                if ( ModuleLibraryPatch::readImportDLLNames( inoutBytes, ModuleLibraryPatch::ImportTable::Load, listImportName ) == false )
                {
                    SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleNotPE32Image", "Module %# is not a PE32+ image this loader can read - refusing its shadow copy", params._moduleName );
                    return false;
                }
                // 이 매니저가 올리지 않은 의존(공용 GameFramework · Engine)은 목록에 없다 — 원래 이름 그대로 이미 올라온 라이브러리에 묶인다.
                for ( const ShadowCopyModuleLibrary& dependencyLibrary : params._listDependencyLibrary )
                {
                    const ShadowLibraryNameState& dependency = *dependencyLibrary._pLibraryName;
                    if ( dependency._original.empty() || dependency._current.empty() )
                        continue;
                    ModuleLibraryPatch::replaceImportDLLName( inoutBytes, dependency._original, dependency._current );
                }

                // 의존 목록에 없이 등록된 모듈을 원본 이름으로 부르면 OS 로더가 원본 DLL 을 한 벌 더 올린다(같은 모듈 두 벌 — 정적 상태 · 타입 등록이 갈린다).
                if ( ModuleLibraryPatch::readImportDLLNames( inoutBytes, ModuleLibraryPatch::ImportTable::Load, listImportName ) == false )
                    return false;
                for ( const string& importName : listImportName )
                {
                    for ( const ShadowCopyModuleLibrary& registeredLibrary : params._listRegisteredLibrary )
                    {
                        const ShadowLibraryNameState& registered   = *registeredLibrary._pLibraryName;
                        const bool                    bOtherModule = registeredLibrary._moduleName != params._moduleName && registered._original.empty() == false;
                        if ( bOtherModule && StringUtil::equals( importName, registered._original, true ) )
                        {
                            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleImportsButDoes", "Module %# imports %# but does not list %# as a dependency - its shadow copy would load a second image of it", params._moduleName,
                                             importName, registeredLibrary._moduleName );
                            return false;
                        }
                    }
                }
                return true;
#else
                // 복사본은 원본에서 막 복사했으므로 SONAME 은 늘 원본 이름이다. 처음 한 번 읽어 둔다(의존 모듈의 NEEDED 가 이 이름을 적고 있다).
                if ( inoutLibraryName._original.empty() )
                    (void)ModuleLibraryPatch::readSoname( inoutBytes, inoutLibraryName._original ); // 못 읽으면(ELF 가 아님) 이름이 비어 아래가 건너뛴다

                if ( inoutLibraryName._original.empty() == false )
                {
                    const string generationName = ModuleLibraryPatch::makeGenerationName( inoutLibraryName._original, ++inoutSerials._libraryNameGeneration );
                    const bool   bRenamed       = generationName.empty() == false &&
                                          ModuleLibraryPatch::replaceDynamicString( inoutBytes, ModuleLibraryPatch::kTagSoname, inoutLibraryName._original, generationName ) > 0;
                    if ( bRenamed )
                        inoutLibraryName._current = generationName;
                }

                // 의존 모듈의 NEEDED 를 그 의존의 지금 이름으로. 연쇄 리로드는 의존 순서로 prepare 하므로, 같은 연쇄에서 바뀌는 의존은 이미
                // 새 이름을 가지고 있다(`_current`). 이 매니저가 로드하지 않은 의존(Engine 등)은 목록에 없어 원래 이름 그대로 둔다.
                for ( const ShadowCopyModuleLibrary& dependencyLibrary : params._listDependencyLibrary )
                {
                    const ShadowLibraryNameState& dependency = *dependencyLibrary._pLibraryName;
                    if ( dependency._original.empty() || dependency._current.empty() )
                        continue;
                    ModuleLibraryPatch::replaceDynamicString( inoutBytes, ModuleLibraryPatch::kTagNeeded, dependency._original, dependency._current );
                }
                return true;
#endif
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ModuleShadowCopy::readModuleFile( const AbsolutePath& path, vector<uint8>& outBytes )
    {
        for ( int32 retryIndex = 0; retryIndex < 10; ++retryIndex )
        {
            if ( FileUtil::readFile( path, outBytes ).has_value() )
                return true;
            ThreadUtil::sleepForMilliseconds( 100 );
        }
        return false;
    }

    bool ModuleShadowCopy::shouldRejectDelayImports( string_view moduleName, string_view modulePath, const vector<uint8>& bytes )
    {
#if defined( SW_PLATFORM_WINDOWS )
        // 지연 import 디렉터리가 있으면 서술자를 읽든 못 읽든 올리지 않는다 — 지연 import 가 없다고 말할 수 없다.
        if ( ModuleLibraryPatch::hasImportDirectory( bytes, ModuleLibraryPatch::ImportTable::Delay ) == false )
            return false;
        vector<string> listDLLName;
        (void)ModuleLibraryPatch::readImportDLLNames( bytes, ModuleLibraryPatch::ImportTable::Delay, listDLLName ); // 로그의 이름만 — 못 읽으면 비어 있다
        SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleDelayLoadedImports", "Module %# (%#) has delay-loaded imports (first: %#, %# DLL(s)) - module images must bind every import when they load, because the "
                                                                            "lld delay-load thunk corrupts the float arguments of the first call. Rebuild it without /DELAYLOAD; refusing to load it",
                         moduleName, modulePath, listDLLName.empty() ? "unreadable import table" : listDLLName.front().c_str(),
                         static_cast<uint32>( listDLLName.size() ) );
        SW_ASSERT( false && "A module image with delay-loaded imports must not be loaded" );
        return true;
#else
        (void)moduleName;
        (void)modulePath;
        (void)bytes;
        return false;
#endif
    }

    bool ModuleShadowCopy::writeShadowCopy( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, AbsolutePath& outShadowPath )
    {
        ++inoutSerials._reloadCount;
        const string       tempName  = makeCopyName( params._moduleName, inoutSerials._reloadCount );
        const AbsolutePath shadowDir = getCopyDirectory();

        // 원본을 한 번 읽어 대조하고(리눅스는 고치고) 복사본으로 쓴다. 대조에 걸리면 복사본을 만들기 전이라 치울 것이 없다.
        vector<uint8> bytes;
        if ( readModuleFile( params._originalModulePath, bytes ) == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedReadModuleShadow", "Failed to read the module for a shadow copy (locked): %#", params._originalModulePath.str() );
            return false;
        }

        // 다이제스트가 없는 모듈도 거절한다. 다이제스트를 박지 않는 빌드 규칙으로 만든 모듈이 대조 없이 로드되지 않게 하기 위해서다(동적 모듈은 모두
        // `sw_register_dynamic_module` 이 다이제스트를 박는다).
        string     moduleDigest;
        const bool bEngineABIMismatch = ModuleLibraryPatch::findEngineABIDigest( bytes, moduleDigest ) == false || moduleDigest != engine::getEngineABIDigest();
        if ( bEngineABIMismatch )
        {
            // 첫 로드면 지킬 옛 모듈이 없다. 엔진과 모듈 중 한쪽만 다시 빌드된 것이므로 둘을 함께 빌드해야 한다.
            const utf8* pHint = params._bReplacingLoadedLibrary ? "keeping the old module; restart to pick up the engine change"
                                                                : "rebuild the engine and its modules together";
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleBuiltAgainstDifferent", "Module %# was built against different Core/Engine headers than the running engine (module %#, engine %#) — %#",
                             params._moduleName, moduleDigest, engine::getEngineABIDigest(), pHint );
            return false;
        }
        if ( shouldRejectDelayImports( params._moduleName, params._originalModulePath.str(), bytes ) )
            return false;
        if ( ModuleShadowCopyInternal::rewriteLibraryNames( params, inoutSerials, inoutLibraryName, bytes ) == false )
        {
            inoutLibraryName._current = inoutLibraryName._loaded;
            return false;
        }

#if defined( SW_PLATFORM_WINDOWS )
        // 로더는 import 를 파일 이름으로 맞춘다 — 복사본 파일 이름이 곧 세대 이름이다. 같은 모듈의 앞 세대와 겹치지 않게 복사본마다 제 폴더에 둔다.
        const AbsolutePath shadowDirectory = shadowDir.join( tempName );
        const AbsolutePath shadowPath      = shadowDirectory.join( inoutLibraryName._current );
        const bool         bWritten        = FileUtil::writeFile( shadowPath, bytes.data(), bytes.size() ).has_value();
#else
        const AbsolutePath shadowPath = shadowDir.join( ModuleLibraryUtil::formatSharedLibraryName( tempName ) );
        const bool         bWritten   = FileUtil::writeFile( shadowPath, bytes.data(), bytes.size() ).has_value();
#endif
        if ( bWritten == false )
        {
            inoutLibraryName._current = inoutLibraryName._loaded;
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedWriteShadowCopy", "Failed to write the shadow copy: %#", shadowPath.c_str() );
            removeArtifacts( shadowPath );
            return false;
        }

        ModuleShadowCopyInternal::copyDebugSymbolsIfPresent( params._originalModulePath, shadowPath );
        outShadowPath = shadowPath;
        return true;
    }

    void ModuleShadowCopy::removeArtifacts( const AbsolutePath& shadowPath )
    {
        if ( shadowPath.empty() )
            return;
        ModuleShadowCopyInternal::tryDeleteFile( shadowPath );
        ModuleShadowCopyInternal::tryDeleteFile( getDebugSymbolPath( shadowPath ) );
#if defined( SW_PLATFORM_WINDOWS )
        // Windows 복사본은 제 폴더(`<모듈>_<번호>/<세대 이름>.dll`)에 있다 — 비었으면 폴더도 지운다(아직 매핑된 것이 남으면 종료 정리 · 주인 정리가 거둔다).
        const AbsolutePath   directoryPath = shadowPath.getParent();
        vector<AbsolutePath> listLeftFile;
        if ( PathText::isPathUnderRoot( getCopyDirectory().str(), directoryPath.str() ) && FileUtil::collectFiles( directoryPath, "", listLeftFile, false ) && listLeftFile.empty() )
            (void)FileUtil::removeDirectory( directoryPath );
#endif
    }

    AbsolutePath ModuleShadowCopy::getDebugSymbolPath( const AbsolutePath& libraryPath )
    {
#if defined( SW_PLATFORM_WINDOWS )
        return libraryPath.removeExtension().appendSuffix( ".pdb" );
#elif defined( SW_PLATFORM_POSIX )
        return libraryPath.removeExtension().appendSuffix( ".debug" );
#else
    #error "Unsupported platform"
#endif
    }

    AbsolutePath ModuleShadowCopy::findBuiltDebugSymbolPath( const AbsolutePath& libraryPath )
    {
        const AbsolutePath besideLibrary = getDebugSymbolPath( libraryPath );
        string_view        fileName;
        PathText::getFileNamePart( besideLibrary.str(), fileName );
        AbsolutePath symbolDirectory = ProcessRoots::get()._binary.join( ModuleLibraryUtil::kSymbolFolder );
        // 옮긴 모듈(게임 팩)은 그 폴더에서 낸 라이브러리일 때만 `Symbols/<폴더>` 다 — 같은 이름의 `Bin/Symbols/SWGame.pdb` 는 활성 게임의 것이다.
        string movedBaseName;
        string movedDirectoryName;
        if ( ModuleLibraryUtil::getModuleSubdirectory( movedBaseName, movedDirectoryName ) )
        {
            const AbsolutePath movedDirectory = ProcessRoots::get()._binary.join( movedDirectoryName );
            if ( PathText::isSameDiskPath( libraryPath.getParent().str(), movedDirectory.str() ) )
                symbolDirectory = symbolDirectory.join( movedDirectoryName );
        }
        AbsolutePath found = symbolDirectory.join( fileName );
        if ( FileUtil::exists( found ) == false )
            found = FileUtil::exists( besideLibrary ) ? besideLibrary : AbsolutePath{};
        return found;
    }

    string ModuleShadowCopy::makeCopyName( string_view moduleName, uint32 serial )
    {
        StringBuilder<constant::file::kMaxPathSize> nameBuilder;
        nameBuilder.append( moduleName ).append( '_' ).append( serial );
        return string{ nameBuilder.c_str() };
    }

    AbsolutePath ModuleShadowCopy::getCopyDirectory()
    {
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.append( "ModuleShadow/" ).append( Process::getCurrentProcessID() );
        return ProcessRoots::get()._run.join( textBuilder.view() );
    }

    uint32 ModuleShadowCopy::removeCopies( const AbsolutePath& directoryPath )
    {
        vector<AbsolutePath> listFile;
        if ( FileUtil::collectFiles( directoryPath, "", listFile, false ) == false )
            return 0; // 아직 아무것도 쓰지 않았다
        vector<AbsolutePath> listFolder;
        (void)FileUtil::collectFolders( directoryPath, listFolder, false ); // 폴더가 없는 자리(리눅스)도 있다 — 파일 정리는 그대로 한다

        uint32 removedCount{ 0 };
        for ( const AbsolutePath& filePath : listFile )
        {
            // 아직 올려 둔 사본은 지워지지 않는다(예상된 실패 — 알리지 않는다).
            if ( FileUtil::tryRemoveFile( filePath ) )
                ++removedCount;
        }

        // Windows 복사본은 제 폴더(`<모듈>_<번호>/<세대 이름>.dll`)에 있다 — 안의 파일을 다 지웠을 때만 폴더를 지운다(아직 매핑된 사본은 남는다).
        for ( const AbsolutePath& folderPath : listFolder )
        {
            vector<AbsolutePath> listCopyFile;
            if ( FileUtil::collectFiles( folderPath, "", listCopyFile, false ) == false )
                continue;
            bool bEmptied{ true };
            for ( const AbsolutePath& copyFilePath : listCopyFile )
            {
                if ( FileUtil::tryRemoveFile( copyFilePath ) == false )
                    bEmptied = false;
            }
            if ( bEmptied && FileUtil::removeDirectory( folderPath ).has_value() )
                ++removedCount;
        }
        return removedCount;
    }
} // namespace sw
