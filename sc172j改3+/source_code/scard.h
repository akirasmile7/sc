#pragma once
#include <cstdio>
#include <winscard.h>

#ifdef _MSC_VER
#pragma comment(lib, "winscard.lib")
#endif

#ifndef _WIN32 // for pcsclite
#define SCardListReadersA SCardListReaders
#define SCardConnectA SCardConnect
#endif

class SmartCard {
	SCARDCONTEXT	_hContext;
	SCARDHANDLE		_hCard;
	LPCSTR			_lpszReaderName;

  public:
	SmartCard()
		: _hContext(0)
		, _hCard(0)
		, _lpszReaderName(0) {
	}

	~SmartCard() {
		release();
	}

	operator SCARDHANDLE() const {
		return _hCard;
	}

	const char *get_reader_name() const {
		return _lpszReaderName;
	}

	void release() {
		if (_hCard)
			::SCardDisconnect(_hCard, SCARD_LEAVE_CARD);
		if (_lpszReaderName)
			::SCardFreeMemory(_hContext, _lpszReaderName);
		if (_hContext)
			::SCardReleaseContext(_hContext);
		_hCard = 0;
		_lpszReaderName = 0;
		_hContext = 0;
	}

	int connect(int reader_index = 0) {
		LONG lResult;
		lResult = ::SCardEstablishContext(SCARD_SCOPE_USER, NULL, NULL, &_hContext);
		if (lResult != SCARD_S_SUCCESS) {
			std::fprintf(stderr, "SCardEstablishContext(): failed %x\n", (int)lResult);
			if (lResult == SCARD_E_NO_SERVICE)
				std::fprintf(stderr, "The Smart card resource manager is not running.\n");
			release();
			return -1;
		}

		DWORD dwAutoAllocate = SCARD_AUTOALLOCATE;
		lResult = ::SCardListReadersA(_hContext, NULL, reinterpret_cast<LPSTR>(&_lpszReaderName), &dwAutoAllocate);
		if (lResult != SCARD_S_SUCCESS) {
			std::fprintf(stderr, "SCardListReaders(): failed %x\n", (int)lResult);
			if (lResult == SCARD_E_NO_READERS_AVAILABLE)
				std::fprintf(stderr, "No smart card reader is available.\n");
			release();
			return -2;
		}

		LPCSTR r = _lpszReaderName;
		while (reader_index > 0 && *r) {
			while (*r) r++;
			r++;
			reader_index--;
		}

		if (!*r) {
			release();
			return -3;
		}

		DWORD dwActiveProtocol;
		lResult = ::SCardConnectA(_hContext, _lpszReaderName, SCARD_SHARE_EXCLUSIVE, SCARD_PROTOCOL_T1, &_hCard, &dwActiveProtocol);
		Sleep(200);
		if (lResult != SCARD_S_SUCCESS) {
			std::fprintf(stderr, "SCardConnect(): failed %x\n", (int)lResult);
			if (lResult == SCARD_W_REMOVED_CARD)
				std::fprintf(stderr, "The smart card has been removed, so further communication is not possible.\n");
			if (lResult == SCARD_E_SHARING_VIOLATION)
				std::fprintf(stderr, "The smart card cannot be accessed because of other outstanding connections.\n");
			release();
			return -4;
		}

		return 0;
	}

  private:
	// undef
	SmartCard(const SmartCard &rhs);
	SmartCard &operator=(const SmartCard &rhs);
};
