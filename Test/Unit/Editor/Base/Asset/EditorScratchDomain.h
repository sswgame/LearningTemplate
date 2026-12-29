/**
 * @file EditorScratchDomain.h
 * @brief 에디터 테스트가 케이스 폴더를 콘텐츠 도메인으로 붙이는 픽스처입니다.
 * @details 엔진 쪽 픽스처(`ScopedScratchDomain`)는 `EngineSubsystems.h` 를 봐 에디터가 include 하지 못한다 — 에디터 창구(`editor::EditorSubsystem::getSubsystem`)를 쓴다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    /** @brief 케이스 폴더 `<scratch>/<domain>` 을 도메인으로 붙이고 사라질 때 뗍니다. */
    class EditorScratchDomain
    {
    public:
        static constexpr const utf8* kDomain = "editortestdomain";

        EditorScratchDomain()
            : _folder{ TestRunner::makeScratchPath( kDomain ) }
            , _bMounted{ SW_FALSE }
        {
            _bMounted = FileUtil::ensureFolderExists( _folder ).has_value() && editor::EditorSubsystem::getSubsystem<AssetPaths>().mountDiskDomain( kDomain, _folder );
            SW_EXPECT_TRUE( _bMounted );
        }
        ~EditorScratchDomain()
        {
            if ( _bMounted )
                (void)editor::EditorSubsystem::getSubsystem<AssetPaths>().unmountDiskDomain( kDomain );
        }
        EditorScratchDomain( const EditorScratchDomain& )            = delete;
        EditorScratchDomain& operator=( const EditorScratchDomain& ) = delete;

        /** @brief 도메인 폴더 아래 @p relativePath 의 디스크 경로입니다(`AbsolutePath::join` — I/O 에 그대로 넘긴다, 글이 필요하면 `.str()`). */
        [[nodiscard]] AbsolutePath makeDiskPath( string_view relativePath ) const { return _folder.join( relativePath ); }
        /** @brief 도메인 폴더 아래 @p relativePath 의 에셋 id 입니다. */
        [[nodiscard]] static string makeID( string_view relativePath )
        {
            StringBuilder<constant::buffer::kMax256> idBuilder;
            idBuilder.appendFormat( "%#/%#", kDomain, relativePath );
            return idBuilder.toString();
        }

    private:
        AbsolutePath _folder;
        uint8        _bMounted : 1;
    };
} // namespace sw::test
