/**
 * @file ScopedAssetTags.h
 * @brief 케이스 동안 프로세스 에셋 태그를 바꾸고, 소멸자에서 태그 · 덮어쓰기 층을 되돌리는 가드입니다(Tests 폴더라 배포에 없다).
 * @details 태그 · 층은 프로세스 값이라 케이스 끝 줄에서 손으로 되돌리면 그 앞의 `SW_REQUIRE_*` 가 진 케이스에서 다음 케이스로 샌다.
 *          케이스가 만든 다시 읽기 목록과, 디스크 도메인 없이 글로 합성한 `testproject/…` 기록도 지운다
 *          (남으면 뒤에 도는 접속 테스트가 접속 대조 목록에서 GUID 없는 에셋을 본다, NetSessionSubsystem.DigestNoGUID).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetTagsTestAccess.h"

namespace sw::test
{
    class ScopedAssetTags
    {
    public:
        explicit ScopedAssetTags( const AssetTagSet& tags )
            : _previous{ sw::AssetTagsTestAccess::exchange( engine::EngineScopeUtil::getSubsystem<AssetTags>(), tags ) }
            , _listPreviousLayer{ engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers() }
        {
        }
        ~ScopedAssetTags()
        {
            AssetComposition& composition = engine::EngineScopeUtil::getSubsystem<AssetComposition>();
            (void)sw::AssetTagsTestAccess::exchange( engine::EngineScopeUtil::getSubsystem<AssetTags>(), _previous );
            (void)composition.setLayers( _listPreviousLayer );
            vector<string> listPending;
            composition.takePendingReload( listPending );
            composition.removeDomain( ScopedScratchDomain::kDomain );
        }
        ScopedAssetTags( const ScopedAssetTags& )            = delete;
        ScopedAssetTags& operator=( const ScopedAssetTags& ) = delete;

    private:
        AssetTagSet    _previous;
        vector<string> _listPreviousLayer;
    };
} // namespace sw::test
