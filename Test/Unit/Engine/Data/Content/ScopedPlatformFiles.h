/**
 * @file ScopedPlatformFiles.h
 * @brief 콘텐츠 트리에 기본 파일과 이 빌드 플랫폼의 전용 파일을 두는 테스트 픽스처입니다.
 * @details 전용 파일은 콘텐츠 트리에서만 덮으므로 붙인 디스크 도메인(`ScopedScratchDomain`)으로 흉내 낼 수 없다(`DomainRoundTripTest` 와 같은 까닭).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    /** @brief `kAssetID` 의 기본 파일(글 `base`)과 전용 파일(글 `platform`), 기본 파일이 없는 `kNoBaseID` 의 전용 파일을 씁니다. 사라질 때 지우고 대상 플랫폼을 되돌립니다. 앞 실행이 남긴 것도 시작에 지웁니다. */
    class ScopedPlatformFiles
    {
    public:
        static constexpr const utf8* kRelative = "tests_platform_content/shared.txt";
        static constexpr const utf8* kAssetID  = "common/tests_platform_content/shared.txt";
        static constexpr const utf8* kNoBaseID = "common/tests_platform_content/no_base.txt";

        ScopedPlatformFiles()
            : _paths{ engine::EngineScopeUtil::getSubsystem<AssetPaths>() }
            , _previousPlatform{ _paths.getTargetPlatform() }
            , _basePath{ AssetPaths::joinContentPath( _paths.getRootFolderPath(), kAssetID ) }
            , _platformRoot{ _paths.getRootFolderPath().join( "common/platform" ) }
            , _platformPath{ _platformRoot.join( build::kPlatformID ).join( "resource" ).join( kRelative ) }
        {
            removeAll();
            _paths.setTargetPlatform( build::kPlatformID );
            SW_EXPECT_TRUE( FileUtil::writeFile( _basePath, "base" ).has_value() );
            SW_EXPECT_TRUE( FileUtil::writeFile( _platformPath, "platform" ).has_value() );
            SW_EXPECT_TRUE( FileUtil::writeFile( _platformPath.getParent().join( "no_base.txt" ), "no base" ).has_value() );
        }
        ~ScopedPlatformFiles()
        {
            removeAll();
            _paths.setTargetPlatform( _previousPlatform );
        }
        ScopedPlatformFiles( const ScopedPlatformFiles& )            = delete;
        ScopedPlatformFiles& operator=( const ScopedPlatformFiles& ) = delete;

        [[nodiscard]] AssetPaths&         getPaths() const { return _paths; }
        [[nodiscard]] const AbsolutePath& getBasePath() const { return _basePath; }
        [[nodiscard]] const AbsolutePath& getPlatformPath() const { return _platformPath; }

    private:
        void removeAll() const
        {
            (void)FileUtil::removeFolder( _basePath.getParent() );
            (void)FileUtil::removeFolder( _platformPath.getParent() );
            // 저장소의 전용 파일이 없으면 이 픽스처가 만든 빈 폴더도 치운다.
            vector<AbsolutePath> listLeft;
            const bool           bListed = FileUtil::isFolder( _platformRoot ) && FileUtil::collectFiles( _platformRoot, "", listLeft, ScanDepth::Recursive );
            if ( bListed && listLeft.empty() )
                (void)FileUtil::removeFolder( _platformRoot );
        }

    private:
        AssetPaths&  _paths;
        string       _previousPlatform;
        AbsolutePath _basePath;
        AbsolutePath _platformRoot;
        AbsolutePath _platformPath;
    };
} // namespace sw::test
