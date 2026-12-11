/**
 * @file NetSimGameRegistry.h
 * @brief 한 프로세스 재생(에디터의 In process 모드)에 쓸 수 있는 게임의 목록입니다. 키트 세션(`INetSimSession`)을 구현한 게임만 이름과 만드는 함수를 올립니다.
 * @details 게임 모듈은 활성 씬 하나를 가정하므로, 월드마다 씬을 따로 쓰는 세션을 직접 구현한 게임만 이 모드를 고를 수 있다(ServerDebug S8).
 *          항목(`NetSimGameEntry`)은 올린 모듈이 소유하고(정적 등록자 `NetSimGameRegistrar` 의 멤버), 모듈이 내려가기 전에 등록자가 뺀다(만드는 함수가 그 모듈의 코드다).
 *          핫 리로드는 옛 이미지의 등록자를 뗀 뒤 새 이미지의 등록자를 붙여 같은 이름이 겹치지 않는다(`ModuleImageLoadScope`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/GameFrameworkExports.h"

namespace sw
{
    class INetSimGame;

    /** @brief 등록된 게임 하나입니다(이름과 게임 객체를 만드는 함수). 올린 모듈이 소유합니다. */
    struct NetSimGameEntry
    {
        static constexpr const utf8* kEntryKind = "Net simulation game";

        string _name;
        unique_ptr<INetSimGame> ( *_pfnCreate )(){ nullptr };

        const string& getEntryName() const { return _name; }
        bool          isEntryValid() const { return _pfnCreate != nullptr; }
        /** @brief 등록 목록입니다(이름순이라 목록 첫 칸(기본 선택)이 모듈 로드 순서에 달리지 않는다). 게임 스레드에서만 만진다. */
        SW_KIT_API static RegistrationList<const NetSimGameEntry>& getEntries();
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetSimGameRegistry
     * @brief 한 프로세스 재생용 게임 목록입니다(전부 static, 게임 스레드에서만 부른다).
     */
    class NetSimGameRegistry : public NamedEntryRegistry<NetSimGameEntry>
    {
    public:
        /** @brief 올라온 게임입니다(이름순). */
        static const vector<const NetSimGameEntry*>& getGames() { return NetSimGameEntry::getEntries().getItems(); }
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetSimGameRegistrar
     * @brief 게임 하나를 모듈이 로드된 동안 한 프로세스 재생의 게임 목록에 올리는 정적 등록자입니다(그 게임의 .cpp 에 하나). 항목을 제가 든다.
     */
    class NetSimGameRegistrar
    {
    public:
        NetSimGameRegistrar( const utf8* pName, unique_ptr<INetSimGame> ( *pfnCreate )(), SourceLocation site = SourceLocation::current() )
            : _entry{ string( pName ), pfnCreate }
            , _registrar{ &_entry, &NetSimGameRegistry::registerEntry, &NetSimGameRegistry::unregisterEntry, site }
        {
        }

        NetSimGameRegistrar( const NetSimGameRegistrar& )            = delete;
        NetSimGameRegistrar& operator=( const NetSimGameRegistrar& ) = delete;

    private:
        NetSimGameEntry                         _entry;     ///< 목록에 오르는 줄(이 등록자와 수명이 같다)
        StaticRegistrar<const NetSimGameEntry*> _registrar; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };
} // namespace sw
