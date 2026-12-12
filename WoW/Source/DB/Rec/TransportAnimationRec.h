#ifndef WOW_SOURCE_DB_REC_TRANSPORTANIMATIONREC_H
#define WOW_SOURCE_DB_REC_TRANSPORTANIMATIONREC_H

#include <cstddef>
#include <cstdint>

class SFileImpl;

class TransportAnimationRec {
    public:
    static const int32_t s_numColumns = 7;
    static const int32_t s_rowSize = 28;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_transportID;
    /* 0008 */ int32_t m_timeIndex;
    /* 000C */ float m_pos [3];
    /* 0018 */ int32_t m_sequenceID;

    TransportAnimationRec();
    ~TransportAnimationRec();
    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);

    // FIX: the client binary-searches this table by transport, see WowClientDB::LoadRecords.
    static bool LookupLess(const TransportAnimationRec& a, const TransportAnimationRec& b) {
        return a.m_transportID != b.m_transportID ? a.m_transportID < b.m_transportID : a.m_timeIndex < b.m_timeIndex;
    }
};

#endif
