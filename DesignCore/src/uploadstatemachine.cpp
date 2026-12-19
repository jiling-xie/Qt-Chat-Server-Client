#include "uploadstatemachine.h"

namespace designcore {

namespace {

bool isTerminal(UploadState s)
{
    return s == UploadState::Completed || s == UploadState::Failed;
}

} // namespace

bool UploadStateMachine::canHandle(UploadEvent ev) const
{
    if (ev == UploadEvent::Error) {
        return !isTerminal(m_state); // 终态不再接受错误事件
    }

    switch (m_state) {
    case UploadState::Queued:
        return ev == UploadEvent::StartHashing;
    case UploadState::Hashing:
        return ev == UploadEvent::HashDone;
    case UploadState::InitPending:
        return ev == UploadEvent::InitNeedsUpload
            || ev == UploadEvent::InitSecondUpload
            || ev == UploadEvent::InitNeedsProof;
    case UploadState::ProofPending:
        return ev == UploadEvent::ProofPassed
            || ev == UploadEvent::ProofFailedFallback;
    case UploadState::Uploading:
        return ev == UploadEvent::PauseRequested
            || ev == UploadEvent::AllChunksAcked;
    case UploadState::Pausing:
        return ev == UploadEvent::PauseCompleted;
    case UploadState::Paused:
        return ev == UploadEvent::Resume;
    case UploadState::Finishing:
        return ev == UploadEvent::FinishResultOk;
    case UploadState::Completed:
    case UploadState::Failed:
        return false;
    }
    return false;
}

bool UploadStateMachine::handle(UploadEvent ev)
{
    if (!canHandle(ev)) {
        return false;
    }

    if (ev == UploadEvent::Error) {
        m_state = UploadState::Failed;
        return true;
    }

    switch (ev) {
    case UploadEvent::StartHashing:
        m_state = UploadState::Hashing;
        break;
    case UploadEvent::HashDone:
        m_state = UploadState::InitPending;
        break;
    case UploadEvent::InitNeedsUpload:
        m_state = UploadState::Uploading;
        break;
    case UploadEvent::InitSecondUpload:
        m_state = UploadState::Completed;
        break;
    case UploadEvent::InitNeedsProof:
        m_state = UploadState::ProofPending;
        break;
    case UploadEvent::ProofPassed:
        m_state = UploadState::Uploading;
        break;
    case UploadEvent::ProofFailedFallback:
        // 证明失败不报错终止，而是回退为普通完整上传（服务端校验仍会兜底）
        m_state = UploadState::Uploading;
        break;
    case UploadEvent::PauseRequested:
        m_state = UploadState::Pausing;
        break;
    case UploadEvent::PauseCompleted:
        m_state = UploadState::Paused;
        break;
    case UploadEvent::Resume:
        m_state = UploadState::Uploading;
        break;
    case UploadEvent::AllChunksAcked:
        m_state = UploadState::Finishing;
        break;
    case UploadEvent::FinishResultOk:
        m_state = UploadState::Completed;
        break;
    case UploadEvent::Error:
        m_state = UploadState::Failed;
        break;
    }
    return true;
}

const char *UploadStateMachine::name(UploadState s)
{
    switch (s) {
    case UploadState::Queued: return "Queued";
    case UploadState::Hashing: return "Hashing";
    case UploadState::InitPending: return "InitPending";
    case UploadState::ProofPending: return "ProofPending";
    case UploadState::Uploading: return "Uploading";
    case UploadState::Pausing: return "Pausing";
    case UploadState::Paused: return "Paused";
    case UploadState::Finishing: return "Finishing";
    case UploadState::Completed: return "Completed";
    case UploadState::Failed: return "Failed";
    }
    return "Unknown";
}

const char *UploadStateMachine::name(UploadEvent ev)
{
    switch (ev) {
    case UploadEvent::StartHashing: return "StartHashing";
    case UploadEvent::HashDone: return "HashDone";
    case UploadEvent::InitNeedsUpload: return "InitNeedsUpload";
    case UploadEvent::InitSecondUpload: return "InitSecondUpload";
    case UploadEvent::InitNeedsProof: return "InitNeedsProof";
    case UploadEvent::ProofPassed: return "ProofPassed";
    case UploadEvent::ProofFailedFallback: return "ProofFailedFallback";
    case UploadEvent::PauseRequested: return "PauseRequested";
    case UploadEvent::PauseCompleted: return "PauseCompleted";
    case UploadEvent::Resume: return "Resume";
    case UploadEvent::AllChunksAcked: return "AllChunksAcked";
    case UploadEvent::FinishResultOk: return "FinishResultOk";
    case UploadEvent::Error: return "Error";
    }
    return "Unknown";
}

} // namespace designcore