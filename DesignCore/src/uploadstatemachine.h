#ifndef DESIGNCORE_UPLOADSTATEMACHINE_H
#define DESIGNCORE_UPLOADSTATEMACHINE_H

namespace designcore {

/*
 * 客户端上传任务状态机（对应设计文档 10.1）：
 *   Queued -> Hashing -> InitPending -> (Completed 秒传 | ProofPending -> Uploading)
 *                     \-> Uploading
 *   Uploading -> Pausing -> Paused -> Uploading
 *   Uploading -> Finishing -> Completed
 *   任意非终态 --Error--> Failed
 * 非法转移返回 false 且不改变当前状态。
 */
enum class UploadState {
    Queued,
    Hashing,
    InitPending,
    ProofPending,
    Uploading,
    Pausing,
    Paused,
    Finishing,
    Completed,
    Failed
};

enum class UploadEvent {
    StartHashing,
    HashDone,
    InitNeedsUpload,
    InitSecondUpload,
    InitNeedsProof,
    ProofPassed,
    ProofFailedFallback,
    PauseRequested,
    PauseCompleted,
    Resume,
    AllChunksAcked,
    FinishResultOk,
    Error
};

class UploadStateMachine
{
public:
    UploadStateMachine() : m_state(UploadState::Queued) {}

    UploadState state() const { return m_state; }
    bool canHandle(UploadEvent ev) const;
    bool handle(UploadEvent ev);

    static const char *name(UploadState s);
    static const char *name(UploadEvent ev);

private:
    UploadState m_state;
};

} // namespace designcore

#endif // DESIGNCORE_UPLOADSTATEMACHINE_H