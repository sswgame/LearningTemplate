/**
 * @file NetSimulationGameRegistry.h
 * @brief 한 프로세스 재생(에디터의 In process 모드)에 쓸 수 있는 게임의 목록입니다. 키트 세션(`INetSimulationSession`)을 구현한 게임만 이름과 만드는 함수를 올립니다.
 * @details 게임 모듈은 활성 씬 하나를 가정하므로, 월드마다 씬을 따로 쓰는 세션을 직접 구현한 게임만 이 모드를 고를 수 있다(ServerDebug S8).
 *          항목(`NetSimulationGameEntry`)은 올린 모듈이 소유하고(정적 등록자 `NetSimulationGameRegistrar` 의 멤버), 모듈이 내려가기 전에 등록자가 뺀다(만드는 함수가 그 모듈의 코드다).
 *          핫 리로드는 옛 이미지의 등록자를 뗀 뒤 새 이미지의 등록자를 붙여 같은 이름이 겹치지 않는다(`ModuleImageLoadScope`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    class INetSimulationGame;

    /**
     * @brief 월드 뷰포트가 처음 잡을 오빗 카메라와 바닥 크기입니다. 게임이 등록할 때 데이터로 건넨다(`NetSimulationGameEntry::_framing`) — 월드 내용을 아는 쪽이 정하므로 뷰포트는 게임 크기를 짐작하지 않는다.
     * @details 각은 라디안이고 피치는 카메라가 대상 위로 올라가는 쪽이 +입니다(뷰포트의 오빗과 같다).
     */
    struct NetSimulationPreviewFraming
    {
        float3  _target{ 0.0f, 0.0f, 0.0f }; ///< 바라보는 점
        float32 _distance{ 10.0f };          ///< 대상에서 카메라까지의 거리
        float32 _yaw{ 0.0f };
        float32 _pitch{ 0.6f };
        float32 _floorSize{ 10.0f }; ///< 뷰포트가 깔아 주는 바닥 한 변(미터). 월드 내용이 바닥을 가지면 0 으로 두어 깔지 않는다
    };

    /** @brief 등록된 게임 하나입니다(이름과 게임 객체를 만드는 함수). 올린 모듈이 소유합니다. */
    struct NetSimulationGameEntry
    {
        static constexpr const utf8* kEntryKind = "Net simulation game";

        string _name;
        unique_ptr<INetSimulationGame> ( *_pfnCreate )(){ nullptr };
        /** @brief 에디터 뷰포트가 처음 잡을 카메라와 바닥입니다. 있으면 뷰포트가 이 카메라로 잡고 조명 환경(방향광 · 하늘 · `_floorSize` 바닥)을 월드 씬에 더합니다. 비면 뷰포트의 기본 카메라 그대로이고 환경을 더하지 않습니다(게임이 자기 조명을 가진다). 화면 없는 하니스는 읽지 않는다. */
        optional<NetSimulationPreviewFraming> _framing{};

        const string& getEntryName() const { return _name; }
        bool          isEntryValid() const { return _pfnCreate != nullptr; }
        /** @brief 등록 목록입니다(이름순이라 목록 첫 칸(기본 선택)이 모듈 로드 순서에 달리지 않는다). 게임 스레드에서만 만진다. */
        SW_DEV_GAME_API static RegistrationList<const NetSimulationGameEntry>& getEntries();
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetSimulationGameRegistry
     * @brief 한 프로세스 재생용 게임 목록입니다(전부 static, 게임 스레드에서만 부른다).
     */
    class NetSimulationGameRegistry : public NamedEntryRegistry<NetSimulationGameEntry>
    {
    public:
        /** @brief 올라온 게임입니다(이름순). */
        static const vector<const NetSimulationGameEntry*>& getGames() { return NetSimulationGameEntry::getEntries().getItems(); }
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetSimulationGameRegistrar
     * @brief 게임 하나를 모듈이 로드된 동안 한 프로세스 재생의 게임 목록에 올리는 정적 등록자입니다(그 게임의 .cpp 에 하나). 항목을 제가 든다.
     */
    class NetSimulationGameRegistrar
    {
    public:
        NetSimulationGameRegistrar( const utf8* pName, unique_ptr<INetSimulationGame> ( *pfnCreate )(), optional<NetSimulationPreviewFraming> framing = {}, SourceLocation site = SourceLocation::current() )
            : _entry{ string( pName ), pfnCreate, framing }
            , _registrar{ &_entry, &NetSimulationGameRegistry::subscribeEntry, site }
        {
        }

        NetSimulationGameRegistrar( const NetSimulationGameRegistrar& )            = delete;
        NetSimulationGameRegistrar& operator=( const NetSimulationGameRegistrar& ) = delete;

    private:
        NetSimulationGameEntry                         _entry;     ///< 목록에 오르는 줄(이 등록자와 수명이 같다)
        StaticRegistrar<const NetSimulationGameEntry*> _registrar; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };
} // namespace sw
