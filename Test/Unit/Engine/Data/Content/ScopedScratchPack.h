/**
 * @file ScopedScratchPack.h
 * @brief 임시 콘텐츠 도메인(`ScopedScratchDomain`)을 팩 하나로 쓰는 테스트 픽스처입니다. 도메인 매니페스트에 데이터 줄을 쓰고 그 GUID 를 색인 사본에 적습니다.
 * @details 만들 때 지금 색인의 사본을 걸고 소멸자가 원래 색인으로 되돌린다. 중간 REQUIRE 로 케이스가 멈춰도 사본이나 빈 색인이 다음 케이스로 남지 않는다.
 *          종류 표(`IAssetTypeSource`)는 도메인을 뗄 때 디스크 도메인 세대가 올라 다시 지어진다. 언리얼 자동화가 임시 마운트 지점과 레지스트리 항목을 함께 등록 · 해제하는 자리다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/IAssetTypeSource.h"

#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

#include <initializer_list>

namespace sw::test
{
    /**
     * @class ScopedScratchPack
     * @brief 임시 도메인을 붙이고 색인 사본을 겁니다. 사라질 때 색인을 되돌리고 도메인을 뗍니다.
     */
    class ScopedScratchPack
    {
    public:
        /** @brief 미니게임 하나만 쓰는 데이터 한 줄(`<Data owner asset/>`)입니다. */
        struct OwnedData
        {
            string_view _owner;
            string_view _relativePath;
        };

        ScopedScratchPack()
            : _domain{}
            , _index{}
        {
        }
        ScopedScratchPack( const ScopedScratchPack& )            = delete;
        ScopedScratchPack& operator=( const ScopedScratchPack& ) = delete;

        [[nodiscard]] const ScopedScratchDomain& getDomain() const { return _domain; }

        /**
         * @brief 도메인 매니페스트(`<도메인>.pack.xml`)를 파일 @p listRelativePath(도메인 폴더 기준, 종류는 접미사)와 묶음 전용 @p listOwned 의 데이터 줄로 쓰고, 줄마다 새 GUID 를 색인 사본에 적은 뒤 종류 표를 다시 짓게 합니다. 못 쓰면 false 입니다.
         * @details 데이터 줄은 제 팩의 에셋만 적을 수 있다(`ContentPackManifest::makeEntryID`). 가리키는 파일은 부르는 쪽이 도메인 아래에 쓴다.
         */
        [[nodiscard]] bool declareData( std::initializer_list<string_view> listRelativePath, std::initializer_list<OwnedData> listOwned = {} ) const
        {
            StringBuilder<constant::buffer::kMax1024> manifest;
            manifest.append( "<ContentPack>" );
            for ( const string_view relativePath : listRelativePath )
            {
                const AssetGUID guid = AssetGUID::create();
                manifest.appendFormat( R"(<Data asset="%#"/>)", guid.toString() );
                AssetIndex::record( guid, ScopedScratchDomain::makeID( relativePath ).str() );
            }
            for ( const OwnedData& owned : listOwned )
            {
                const AssetGUID guid = AssetGUID::create();
                manifest.appendFormat( R"(<Data owner="%#" asset="%#"/>)", owned._owner, guid.toString() );
                AssetIndex::record( guid, ScopedScratchDomain::makeID( owned._relativePath ).str() );
            }
            manifest.append( "</ContentPack>" );
            StringBuilder<constant::buffer::kMax256> manifestName;
            manifestName.appendFormat( "%#.pack.xml", ScopedScratchDomain::kDomain );
            if ( FileUtil::writeFile( _domain.makeDiskPath( manifestName.view() ), manifest.view() ).has_value() == false )
                return false;
            engine::EngineScopeUtil::getSubsystem<IAssetTypeSource>().invalidate(); // 붙인 뒤 매니페스트를 새로 썼다
            return true;
        }

    private:
        ScopedScratchDomain _domain;
        ScopedAssetIndex    _index; ///< 도메인 뒤에 선언한다 — 색인을 먼저 되돌리고 도메인을 뗀다
    };
} // namespace sw::test
