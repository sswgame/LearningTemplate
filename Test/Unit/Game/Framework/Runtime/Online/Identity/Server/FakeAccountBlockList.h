/**
 * @file FakeAccountBlockList.h
 * @brief 온라인 테스트가 함께 쓰는 계정 차단 목록 가짜입니다(Tests 폴더라 배포에 없다). 차단 쌍 · 관계를 아직 읽지 않은 계정 · 저장소 읽기 실패를 칸으로 정한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"

namespace sw::test
{
    class FakeAccountBlockList final : public IAccountBlockList
    {
    public:
        vector<pair<AccountID, AccountID>> _listBlocked{};       ///< (막은 사람, 막힌 사람)
        vector<AccountID>                  _listUnknownOwner{};  ///< 관계를 이 서버가 아직 읽지 않은 계정(그 계정이 주인이면 Unknown)
        bool                               _bReadFails{ false }; ///< 저장소 읽기(`readContact`)가 실패해 두 방향 모두 Unknown 이다

    private:
        AccountBlockState getLocalBlockState( AccountID ownerID, AccountID otherID ) const override
        {
            if ( VectorUtil::contains( _listUnknownOwner, ownerID ) )
                return AccountBlockState::Unknown;
            return VectorUtil::contains( _listBlocked, make_pair( ownerID, otherID ) ) ? AccountBlockState::Blocked : AccountBlockState::NotBlocked;
        }

        AccountContact readStoredContact( IServiceStoreConnection& /*connection*/, AccountID fromID, AccountID toID ) const override
        {
            if ( _bReadFails )
                return AccountContact{ fromID, toID, AccountBlockState::Unknown, AccountBlockState::Unknown };
            return AccountContact{ fromID, toID, getLocalBlockState( fromID, toID ), getLocalBlockState( toID, fromID ) };
        }
    };
} // namespace sw::test
