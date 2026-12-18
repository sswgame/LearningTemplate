/**
 * @file AccountBlockTestList.h
 * @brief 테스트가 칸으로 답을 정하는 계정 차단 목록입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw::test
{
    /** @brief (막은 사람, 막힌 사람) 쌍이면 Blocked, 관계를 아직 읽지 않은 주인이면 Unknown 입니다. `_bReadFails` 이면 저장소 읽기가 실패한다. */
    class AccountBlockTestList final : public IAccountBlockList
    {
    public:
        vector<pair<AccountID, AccountID>> _listBlocked{};
        vector<AccountID>                  _listUnknownOwner{};
        bool                               _bReadFails{ false };

        AccountBlockState queryBlock( AccountID ownerID, AccountID otherID ) const override
        {
            if ( VectorUtil::contains( _listUnknownOwner, ownerID ) )
                return AccountBlockState::Unknown;
            return VectorUtil::contains( _listBlocked, make_pair( ownerID, otherID ) ) ? AccountBlockState::Blocked : AccountBlockState::NotBlocked;
        }

        ServiceStoreResult readBlockState( IServiceStoreConnection& /*connection*/, AccountID ownerID, AccountID otherID, AccountBlockState& outState ) const override
        {
            outState = _bReadFails ? AccountBlockState::Unknown : queryBlock( ownerID, otherID );
            return _bReadFails ? ServiceStoreResult::Unavailable : ServiceStoreResult::Ok;
        }
    };
} // namespace sw::test
