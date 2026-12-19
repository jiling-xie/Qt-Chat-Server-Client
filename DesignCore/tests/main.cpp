#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#include "framecodec.h"
#include "progress.h"
#include "proofservice.h"
#include "repository.h"
#include "scheduler.h"
#include "security.h"
#include "storage.h"
#include "uploadcoordinator.h"
#include "uploadstatemachine.h"

using namespace designcore;

static int g_passed = 0;
static int g_failed = 0;

static void check(bool cond, const char *name)
{
    if (cond) {
        ++g_passed;
        std::printf("[PASS] %s\n", name);
    } else {
        ++g_failed;
        std::printf("[FAIL] %s\n", name);
    }
}

static const qint64 MB = 1024LL * 1024LL;

template <typename Pred>
static bool waitUntil(Pred pred, int timeoutMs = 5000)
{
    for (int waited = 0; waited < timeoutMs; waited += 2) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return pred();
}

static QByteArray makeContent(int size, int seed)
{
    QByteArray out(size, Qt::Uninitialized);
    quint32 x = quint32(seed) * 2654435761u + 12345u;
    for (int i = 0; i < size; ++i) {
        x = x * 1664525u + 1013904223u;
        out[i] = char((x >> 16) & 0xFF);
    }
    return out;
}

static bool writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    const bool ok = (f.write(data) == data.size());
    f.close();
    return ok;
}

// 测试辅助：读取文件 sha256 并输出大小
static QByteArray sha256OfFileOk(const QString &path, qint64 *sizeOut)
{
    return BlobStore::sha256OfFile(path, sizeOut);
}

/* ======================== 1. 帧协议 / 粘包 ======================== */

static void testFrameCodec()
{
    Frame f;
    f.type = 0x0102;
    f.flags = 0;
    f.requestId = 0x1122334455667788ULL;
    f.payload = QByteArray("hello");

    QString err;
    const QByteArray raw = FrameCodec::encode(f, &err);
    check(raw.size() == kFrameHeaderSize + 5, "frame encode header+payload size");
    check(quint8(raw.at(0)) == 0x43 && quint8(raw.at(1)) == 0x44
              && quint8(raw.at(2)) == 0x46 && quint8(raw.at(3)) == 0x52,
          "frame magic big-endian CDFR");
    check(quint8(raw.at(6)) == 0x01 && quint8(raw.at(7)) == 0x02, "frame type big-endian");
    check(quint8(raw.at(11)) == 24, "frame headerSize field 24");
    check(quint8(raw.at(15)) == 5, "frame payloadSize field 5");
    check(quint8(raw.at(16)) == 0x11 && quint8(raw.at(23)) == 0x88, "frame requestId big-endian");

    FrameDecoder dec;
    Frame out;
    dec.feed(raw);
    check(dec.next(out, &err) == FrameDecoder::FrameReady, "decoder whole frame ready");
    check(out.type == f.type && out.flags == 0 && out.requestId == f.requestId
              && out.payload == f.payload,
          "decoder fields match");
    check(dec.next(out, &err) == FrameDecoder::NeedMore, "decoder empty -> NeedMore");
    check(dec.bufferedBytes() == 0, "decoder buffer consumed");

    // 半包：先给 5 字节，再给帧头剩余 + 2 字节负载，最后给剩余负载
    FrameDecoder dec2;
    dec2.feed(raw.left(5));
    check(dec2.next(out, &err) == FrameDecoder::NeedMore, "decoder 5 bytes -> NeedMore");
    dec2.feed(raw.mid(5, kFrameHeaderSize + 2 - 5));
    check(dec2.next(out, &err) == FrameDecoder::NeedMore, "decoder header + partial payload -> NeedMore");
    dec2.feed(raw.mid(kFrameHeaderSize + 2));
    check(dec2.next(out, &err) == FrameDecoder::FrameReady && out.payload == QByteArray("hello"),
          "decoder remaining bytes -> FrameReady");

    // 粘包：两帧拼在一次 recv 里
    Frame f2 = f;
    f2.type = 0x0203;
    f2.requestId = 99;
    f2.payload = QByteArray("world!!!");
    const QByteArray raw2 = FrameCodec::encode(f2, &err);
    FrameDecoder dec3;
    dec3.feed(raw + raw2);
    Frame a, b;
    check(dec3.next(a, &err) == FrameDecoder::FrameReady && a.type == 0x0102
              && a.payload == QByteArray("hello"),
          "sticky first frame");
    check(dec3.next(b, &err) == FrameDecoder::FrameReady && b.type == 0x0203 && b.requestId == 99
              && b.payload == QByteArray("world!!!"),
          "sticky second frame");
    check(dec3.next(a, &err) == FrameDecoder::NeedMore, "sticky third -> NeedMore");

    // 非法帧头一律拒绝
    QByteArray badMagic = raw;
    badMagic[0] = char(0x00);
    FrameDecoder dec4;
    dec4.feed(badMagic);
    check(dec4.next(out, &err) == FrameDecoder::Error && !err.isEmpty(), "bad magic -> Error");
    check(dec4.bufferedBytes() == 0, "bad magic clears buffer");
    dec4.feed(raw);
    check(dec4.next(out, &err) == FrameDecoder::FrameReady, "decoder recovers after error");

    QByteArray badVersion = raw;
    badVersion[5] = char(9);
    FrameDecoder dec5;
    dec5.feed(badVersion);
    check(dec5.next(out, &err) == FrameDecoder::Error, "bad version -> Error");

    QByteArray badFlags = raw;
    badFlags[9] = char(1);
    FrameDecoder dec6;
    dec6.feed(badFlags);
    check(dec6.next(out, &err) == FrameDecoder::Error, "nonzero flags -> Error");

    QByteArray badHdr = raw;
    badHdr[11] = char(16);
    FrameDecoder dec8;
    dec8.feed(badHdr);
    check(dec8.next(out, &err) == FrameDecoder::Error, "wrong headerSize -> Error");

    QByteArray huge = raw;
    huge[12] = char(0xFF);
    huge[13] = char(0xFF);
    huge[14] = char(0xFF);
    huge[15] = char(0xFF);
    FrameDecoder dec7(1024 * 1024);
    dec7.feed(huge);
    check(dec7.next(out, &err) == FrameDecoder::Error, "oversized payload rejected without allocation");

    Frame badFrame = f;
    badFrame.flags = 1;
    QString e2;
    check(FrameCodec::encode(badFrame, &e2).isEmpty() && !e2.isEmpty(), "encode rejects nonzero flags");

    FrameDecoder dec9(1024);
    dec9.feed(raw.left(12));
    check(dec9.next(out, &err) == FrameDecoder::NeedMore && dec9.bufferedBytes() == 12,
          "partial header keeps buffer");
}

/* ======================== 2. 密码 / 会话 / 通道绑定 ======================== */

static void testSecurity()
{
    check(randomBytes(16).size() == 16, "randomBytes size");
    check(randomBytes(16) != randomBytes(16), "randomBytes distinct");
    check(sha256(QByteArray("abc")).size() == 32, "sha256 size 32");
    check(sha256(QByteArray("abc")).toHex()
              == QByteArray("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "sha256 abc known vector");
    check(constantTimeEquals(QByteArray("same"), QByteArray("same")), "constantTimeEquals equal");
    check(!constantTimeEquals(QByteArray("same"), QByteArray("samf")), "constantTimeEquals diff");
    check(!constantTimeEquals(QByteArray("same"), QByteArray("same1")),
          "constantTimeEquals diff length");

    const PasswordRecord rec = PasswordHasher::hash(QStringLiteral("Passw0rd!"), 20000);
    check(rec.salt.size() == 16 && rec.key.size() == 32 && rec.iterations == 20000,
          "pbkdf2 record shape");
    check(rec.key != QByteArray("Passw0rd!"), "pbkdf2 does not store plaintext");
    check(PasswordHasher::verify(QStringLiteral("Passw0rd!"), rec), "pbkdf2 verify ok");
    check(!PasswordHasher::verify(QStringLiteral("passw0rd!"), rec), "pbkdf2 verify wrong password");
    PasswordRecord tampered = rec;
    tampered.key[0] = char(tampered.key.at(0) ^ 0xFF);
    check(!PasswordHasher::verify(QStringLiteral("Passw0rd!"), tampered), "pbkdf2 tampered key fails");
    const PasswordRecord rec2 = PasswordHasher::hash(QStringLiteral("Passw0rd!"), 20000);
    check(rec2.key != rec.key && rec2.salt != rec.salt, "pbkdf2 unique salt per record");

    SessionStore store;
    const QByteArray token = store.createSession(42, 1000, 60000);
    check(token.size() == 32, "session token 32 bytes");
    check(store.sessionCount() == 1, "session stored once");
    check(token != sha256(token), "session keeps hash only");
    int uid = -1;
    check(store.verifyToken(token, 2000, &uid) && uid == 42, "verify token ok");
    check(!store.verifyToken(randomBytes(32), 2000), "verify unknown token rejected");
    check(store.verifyToken(token, 1000 + 60000), "verify token at exact expiry ok");
    check(!store.verifyToken(token, 1000 + 60000 + 1), "expired token rejected");

    check(store.bindChannel(token, 2000, 11, false), "bind control channel");
    check(store.isChannelBound(token, 11, false), "control channel bound");
    check(!store.isChannelBound(token, 12, false), "other conn not bound as control");
    check(store.bindChannel(token, 2000, 22, true), "bind data channel");
    check(store.isChannelBound(token, 22, true), "data channel bound");
    check(!store.isChannelBound(token, 22, false) && !store.isChannelBound(token, 11, true),
          "channel roles separated");

    const QByteArray token2 = store.createSession(43, 1000, 60000);
    check(!store.bindChannel(token2, 2000, 33, true), "data bind requires control bind first");
    check(!store.bindChannel(token2, 70000, 33, false), "expired token cannot bind");

    check(store.revoke(token), "revoke session");
    check(!store.verifyToken(token, 2000), "revoked token rejected");
    check(!store.bindChannel(token, 2000, 33, false), "revoked token cannot bind");
}

/* ======================== 3. 持有证明 ======================== */

static void testProofService()
{
    QTemporaryDir dir;
    check(dir.isValid(), "proof temp dir");
    const QByteArray blob = makeContent(200 * 1024, 7);
    const QString blobPath = dir.path() + QStringLiteral("/blob.bin");
    check(writeFile(blobPath, blob), "proof write blob");

    ProofService svc(30000, 64 * 1024, 3, 4096);
    ProofChallenge ch;
    QString err;
    check(svc.createChallenge(1, quint64(blob.size()), 1000, &ch, &err),
          "create challenge for 200KB");
    check(ch.proofId.size() == 16 && ch.nonce.size() == 32, "challenge id/nonce sizes");
    check(ch.ranges.size() == 3, "challenge 3 ranges");
    bool inRange = true;
    for (int i = 0; i < ch.ranges.size(); ++i) {
        const ByteRange &r = ch.ranges.at(i);
        if (r.length != 4096 || r.offset + r.length > quint64(blob.size())) inRange = false;
    }
    check(inRange, "challenge ranges within file");

    ProofAnswer ans;
    check(ProofService::computeAnswer(blobPath, ch, &ans, &err), "client computes proof answer");
    check(ans.proofId == ch.proofId && ans.rangeDigests.size() == 3, "answer shape");
    check(svc.verifyAnswer(ans, 1, 1000, blobPath, &err), "proof verify ok");
    check(!svc.verifyAnswer(ans, 1, 1000, blobPath, &err), "proof answer replay rejected");

    ProofChallenge ch2;
    check(svc.createChallenge(1, quint64(blob.size()), 1000, &ch2), "create challenge 2");
    ProofAnswer ans2;
    check(ProofService::computeAnswer(blobPath, ch2, &ans2), "compute answer 2");
    check(!svc.verifyAnswer(ans2, 2, 1000, blobPath, &err), "proof wrong user rejected");

    ProofChallenge ch3;
    check(svc.createChallenge(1, quint64(blob.size()), 1000, &ch3), "create challenge 3");
    ProofAnswer ans3;
    check(ProofService::computeAnswer(blobPath, ch3, &ans3), "compute answer 3");
    check(!svc.verifyAnswer(ans3, 1, 1000 + 30001, blobPath, &err), "proof expired rejected");

    ProofChallenge ch4;
    check(svc.createChallenge(1, quint64(blob.size()), 1000, &ch4), "create challenge 4");
    ProofAnswer ans4;
    check(ProofService::computeAnswer(blobPath, ch4, &ans4), "compute answer 4");
    QByteArray tampered = blob;
    const int pos = int(ch4.ranges.at(0).offset) + 10;
    tampered[pos] = char(tampered.at(pos) ^ 0xFF);
    const QString tamperedPath = dir.path() + QStringLiteral("/tampered.bin");
    check(writeFile(tamperedPath, tampered), "write tampered blob");
    check(!svc.verifyAnswer(ans4, 1, 1000, tamperedPath, &err), "proof tampered blob rejected");

    ProofChallenge small;
    check(!svc.createChallenge(1, 1024, 1000, &small, &err), "small file skips proof");
}

/* ======================== 4. 两级进度 / credit / 有界队列 ======================== */

static void testProgressCreditQueue()
{
    ProgressTracker t(10 * MB, 4 * MB, 2000);
    check(t.snapshot().acceptedOffset == 0 && t.snapshot().durableOffset == 0 && t.epoch() == 0,
          "progress initial zero");
    check(t.acceptChunk(0, int(4 * MB), 100), "accept first 4MB");
    check(t.snapshot().acceptedOffset == 4 * MB && t.snapshot().durableOffset == 0,
          "accepted ahead of durable");
    check(t.needsCheckpoint(150), "byte threshold triggers checkpoint");
    check(t.applyCheckpointResult(0, 4 * MB, 100), "apply checkpoint epoch 0");
    check(t.snapshot().durableOffset == 4 * MB, "durable advanced to 4MB");
    check(!t.needsCheckpoint(150), "no checkpoint right after apply");
    check(t.needsCheckpoint(2100), "time threshold triggers checkpoint");

    check(!t.acceptChunk(8 * MB, int(MB)), "jump beyond accepted rejected");
    check(!t.acceptChunk(10 * MB, 1), "accept beyond total rejected");
    check(!t.acceptChunk(-1, 10), "negative offset rejected");
    check(!t.acceptChunk(0, 0), "zero length rejected");
    check(t.snapshot().acceptedOffset == 4 * MB, "accepted unchanged after rejects");

    check(t.acceptChunk(0, int(4 * MB), 200), "duplicate retransmit accepted idempotently");
    check(t.snapshot().acceptedOffset == 4 * MB, "duplicate does not advance accepted");

    check(t.acceptChunk(4 * MB, int(4 * MB), 200), "accept next 4MB");
    check(t.snapshot().acceptedOffset == 8 * MB, "accepted 8MB");

    check(t.beginNewEpoch() == 1, "beginNewEpoch bumps epoch");
    check(t.snapshot().acceptedOffset == 4 * MB && t.snapshot().durableOffset == 4 * MB,
          "new epoch rolls accepted back to durable");
    check(!t.applyCheckpointResult(0, 8 * MB), "stale epoch checkpoint dropped");
    check(t.snapshot().durableOffset == 4 * MB, "durable unchanged after stale drop");
    check(t.acceptChunk(4 * MB, int(4 * MB), 220), "re-accept 4..8MB in new epoch");
    check(t.applyCheckpointResult(1, 8 * MB), "current epoch checkpoint applied");
    check(t.snapshot().durableOffset == 8 * MB, "durable 8MB after new epoch checkpoint");

    check(t.acceptChunk(8 * MB, int(2 * MB), 300), "accept tail 2MB");
    check(t.complete(), "tracker complete at 10MB");
    check(t.applyCheckpointResult(1, 99 * MB), "apply oversized durable candidate");
    check(t.snapshot().durableOffset == 10 * MB, "durable clamped to accepted");

    CreditWindow credit(8 * MB);
    check(credit.available() == 8 * MB, "credit initial");
    check(credit.consume(4 * MB) && credit.consume(4 * MB), "consume two credits");
    check(credit.available() == 0, "credit exhausted");
    check(!credit.consume(1), "consume without credit rejected");
    credit.returnCredit(4 * MB);
    check(credit.available() == 4 * MB && credit.consume(4 * MB), "returned credit usable");

    BoundedQueue<int> q(2);
    check(q.capacity() == 2 && q.size() == 0, "queue initial");
    check(q.push(1) && q.push(2), "queue push to capacity");
    check(!q.push(3), "queue full push rejected (Overloaded)");
    int v = 0;
    check(q.pop(v) && v == 1, "queue FIFO pop 1");
    check(q.tryPop(v) && v == 2, "queue FIFO tryPop 2");
    check(!q.tryPop(v), "queue empty tryPop false");
    q.close();
    check(!q.pop(v), "queue pop after close returns false");
    check(!q.push(4), "queue push after close returns false");
}

/* ======================== 5. DRR 公平调度 ======================== */

static void testDrr()
{
    {
        DrrScheduler s;
        s.addTask(1, MB);
        s.addTask(2, MB);
        int a = s.next();
        s.consume(a, MB);
        int b = s.next();
        s.consume(b, MB);
        int a2 = s.next();
        s.consume(a2, MB);
        int b2 = s.next();
        s.consume(b2, MB);
        check(a == 1 && b == 2 && a2 == 1 && b2 == 2, "drr alternates equal quantum tasks");
    }

    {
        DrrScheduler s;
        s.addTask(1, MB);
        s.addTask(2, MB);
        int count1 = 0, count2 = 0;
        for (int i = 0; i < 20; ++i) {
            const int id = s.next();
            if (id == 1) {
                ++count1;
                s.consume(1, 4 * MB);
            } else if (id == 2) {
                ++count2;
                s.consume(2, MB);
            }
        }
        check(count1 == 4 && count2 == 16, "drr large sender gets fewer turns, small sender not starved");
    }

    {
        DrrScheduler s;
        s.addTask(1, MB);
        s.addTask(2, MB);
        s.setEligible(2, false); // 任务 2 没有 credit / 没有数据
        bool onlyOne = true;
        for (int i = 0; i < 5; ++i) {
            const int id = s.next();
            if (id != 1) onlyOne = false;
            s.consume(1, MB);
        }
        check(onlyOne, "drr skips ineligible task");
        s.setEligible(2, true);
        s.setActive(1, false);
        s.setEligible(2, false);
        check(s.next() == -1, "drr returns -1 when nothing eligible");
        s.setActive(1, true);
        check(s.next() == 1, "drr resumes after task becomes eligible again");
        s.removeTask(1);
        check(s.taskCount() == 1 && s.next() == -1, "drr removeTask works");
    }
}

/* ======================== 6. staging / blob / 孤儿对账 ======================== */

static void testBlobStore()
{
    QTemporaryDir dir;
    check(dir.isValid(), "blob temp dir");
    BlobStore store(dir.path());

    const QByteArray content = makeContent(1000000, 11);
    const QByteArray sha = sha256(content);

    check(store.writeStaging("t1", 0, content.mid(0, 400000)), "write staging part 1");
    check(store.writeStaging("t1", 400000, content.mid(400000, 400000)), "write staging part 2");
    check(store.writeStaging("t1", 800000, content.mid(800000)), "write staging part 3");
    check(store.stagingSize("t1") == content.size(), "staging size matches");
    check(store.syncStaging("t1"), "syncStaging fsync ok");

    QString storeKey;
    QString err;
    check(store.finalize("t1", sha, content.size(), &storeKey, &err), "finalize publishes blob");
    check(storeKey == store.storeKeyFor(sha), "store key derived from sha256");
    check(storeKey.startsWith(QStringLiteral("blobs/")), "store key bucketed layout");
    const QString blobPath = store.blobPathFor(storeKey);
    check(QFile::exists(blobPath), "blob file exists at content address");
    check(!QFile::exists(store.stagingPath("t1")), "staging removed after publish");
    qint64 blobSize = -1;
    check(sha256OfFileOk(blobPath, &blobSize) == sha && blobSize == content.size(),
          "published blob hash and size match");

    // 幂等发布：同内容再次 finalize 只保留一份 blob
    check(store.writeStaging("t1", 0, content), "rewrite staging same content");
    QString storeKeyAgain;
    check(store.finalize("t1", sha, content.size(), &storeKeyAgain, &err), "finalize idempotent");
    check(storeKeyAgain == storeKey && store.listBlobStoreKeys().size() == 1, "only one blob after idempotent finalize");

    // 校验失败：保留 staging，不发布
    const QByteArray badData = QByteArray("bad data");
    check(store.writeStaging("t2", 0, badData), "write bad staging");
    check(!store.finalize("t2", sha256(QByteArray("other")), badData.size(), nullptr, &err),
          "finalize rejects wrong sha256");
    check(QFile::exists(store.stagingPath("t2")), "staging kept on hash mismatch");
    check(!store.finalize("t2", sha256(badData), badData.size() + 1, nullptr, &err),
          "finalize rejects wrong size");
    check(!store.finalize("no-such-key", sha, content.size(), nullptr, &err),
          "finalize missing staging fails");

    // 截断恢复
    check(store.writeStaging("t3", 0, content), "write staging t3");
    check(store.truncateStaging("t3", 400000), "truncate staging to 400000");
    check(store.stagingSize("t3") == 400000, "staging size after truncate");
    check(store.truncateStaging("t3", 0), "truncate staging to 0");
    check(store.stagingSize("t3") == 0, "staging size zero");

    // 孤儿对账
    const QByteArray content2 = makeContent(300000, 23);
    const QByteArray sha2 = sha256(content2);
    check(store.writeStaging("t4", 0, content2), "write staging t4");
    QString storeKey2;
    check(store.finalize("t4", sha2, content2.size(), &storeKey2, &err), "finalize second blob");
    QSet<QString> referenced;
    referenced.insert(storeKey);
    const QStringList orphans = store.findOrphans(referenced);
    check(orphans.size() == 1 && orphans.at(0) == storeKey2, "orphan blob detected");
    referenced.insert(storeKey2);
    check(store.findOrphans(referenced).isEmpty(), "no orphan when all referenced");
    check(store.removeBlob(storeKey2), "remove blob");
    check(store.listBlobStoreKeys().size() == 1, "blob removed from disk");
}

/* ======================== 7. StorageExecutor 路由 / 背压 ======================== */

static void testStorageExecutor()
{
    {
        StorageExecutor ex(2, 16);
        const QByteArray key = QByteArray("transfer-A");
        const int idx1 = ex.workerIndexForKey(key);
        bool stable = (idx1 >= 0 && idx1 < 2);
        for (int i = 0; i < 20; ++i) {
            if (ex.workerIndexForKey(key) != idx1) stable = false;
        }
        check(stable, "same key maps to same worker");

        std::mutex m;
        std::vector<int> order;
        std::vector<std::thread::id> tids;
        std::atomic<int> done(0);
        bool allSubmitted = true;
        for (int i = 0; i < 10; ++i) {
            const bool ok = ex.submit(key, [&, i]() {
                {
                    std::lock_guard<std::mutex> lock(m);
                    order.push_back(i);
                    tids.push_back(std::this_thread::get_id());
                }
                ++done;
            });
            if (!ok) allSubmitted = false;
        }
        check(allSubmitted, "submit 10 jobs same key");
        check(waitUntil([&]() { return done.load() == 10; }), "all 10 jobs done");
        bool inOrder = (order.size() == 10);
        for (int i = 0; i < int(order.size()) && inOrder; ++i) {
            if (order.at(i) != i) inOrder = false;
        }
        check(inOrder, "same-key jobs executed in FIFO order");
        bool sameThread = (tids.size() == 10);
        for (size_t i = 1; i < tids.size() && sameThread; ++i) {
            if (tids.at(i) != tids.at(0)) sameThread = false;
        }
        check(sameThread, "same-key jobs all on one worker thread");
    }

    {
        StorageExecutor small(1, 2);
        std::atomic<bool> started(false);
        std::atomic<bool> release(false);
        std::atomic<int> fastDone(0);
        check(small.submit("k", [&]() {
                  started = true;
                  while (!release.load()) {
                      std::this_thread::sleep_for(std::chrono::milliseconds(1));
                  }
              }),
              "submit blocking job");
        check(waitUntil([&]() { return started.load(); }), "blocking job started on worker");
        check(small.submit("k", [&]() { ++fastDone; }), "queue slot 1 accepted");
        check(small.submit("k", [&]() { ++fastDone; }), "queue slot 2 accepted");
        check(!small.submit("k", [&]() { ++fastDone; }), "queue full -> submit false (Overloaded)");
        release = true;
        check(waitUntil([&]() { return fastDone.load() == 2; }), "queued jobs drained after release");
        check(waitUntil([&]() { return small.pendingCount() == 0; }), "pending count back to zero");
        small.shutdown();
        check(!small.submit("k", []() {}), "submit after shutdown returns false");
    }
}

/* ======================== 8. 客户端状态机 ======================== */

static void testStateMachine()
{
    UploadStateMachine sm;
    check(sm.state() == UploadState::Queued, "sm initial Queued");
    check(!sm.handle(UploadEvent::PauseRequested), "sm illegal Queued+PauseRequested rejected");
    check(sm.state() == UploadState::Queued, "sm state unchanged after illegal event");
    check(sm.handle(UploadEvent::StartHashing) && sm.state() == UploadState::Hashing, "sm Queued->Hashing");
    check(!sm.handle(UploadEvent::InitNeedsUpload), "sm illegal Hashing+InitNeedsUpload rejected");
    check(sm.handle(UploadEvent::HashDone) && sm.state() == UploadState::InitPending, "sm Hashing->InitPending");
    check(sm.handle(UploadEvent::InitNeedsProof) && sm.state() == UploadState::ProofPending, "sm InitPending->ProofPending");
    check(sm.handle(UploadEvent::ProofFailedFallback) && sm.state() == UploadState::Uploading,
          "sm ProofFailedFallback -> Uploading");
    check(sm.handle(UploadEvent::PauseRequested) && sm.state() == UploadState::Pausing, "sm Uploading->Pausing");
    check(sm.handle(UploadEvent::PauseCompleted) && sm.state() == UploadState::Paused, "sm Pausing->Paused");
    check(sm.handle(UploadEvent::Resume) && sm.state() == UploadState::Uploading, "sm Paused->Uploading");
    check(sm.handle(UploadEvent::AllChunksAcked) && sm.state() == UploadState::Finishing, "sm Uploading->Finishing");
    check(sm.handle(UploadEvent::FinishResultOk) && sm.state() == UploadState::Completed, "sm Finishing->Completed");
    check(!sm.handle(UploadEvent::Error) && sm.state() == UploadState::Completed, "sm terminal ignores Error");
    check(!sm.handle(UploadEvent::StartHashing), "sm terminal ignores StartHashing");

    UploadStateMachine second;
    second.handle(UploadEvent::StartHashing);
    second.handle(UploadEvent::HashDone);
    check(second.handle(UploadEvent::InitSecondUpload) && second.state() == UploadState::Completed,
          "sm InitPending->Completed (instant upload)");

    UploadStateMachine third;
    third.handle(UploadEvent::StartHashing);
    third.handle(UploadEvent::HashDone);
    check(third.handle(UploadEvent::InitNeedsUpload) && third.state() == UploadState::Uploading,
          "sm InitPending->Uploading");
    check(third.handle(UploadEvent::Error) && third.state() == UploadState::Failed, "sm Error -> Failed");
    check(!third.handle(UploadEvent::Resume), "sm Failed cannot Resume");

    UploadStateMachine fourth;
    check(fourth.handle(UploadEvent::Error) && fourth.state() == UploadState::Failed, "sm Queued Error -> Failed");

    UploadStateMachine fifth;
    fifth.handle(UploadEvent::StartHashing);
    fifth.handle(UploadEvent::HashDone);
    fifth.handle(UploadEvent::InitNeedsProof);
    check(fifth.handle(UploadEvent::ProofPassed) && fifth.state() == UploadState::Uploading,
          "sm ProofPassed -> Uploading");

    check(QString::fromLatin1(UploadStateMachine::name(UploadState::ProofPending)) == QStringLiteral("ProofPending"),
          "sm state name");
}

/* ======================== 9. 协调器：epoch 丢弃旧 checkpoint ======================== */

static void testCoordinator()
{
    StorageExecutor ex(2, 8);
    UploadCoordinator coord(ex);

    const QString id = QStringLiteral("T1");
    check(coord.createTransfer(id, 10 * MB, 4 * MB), "coordinator create transfer");
    check(!coord.createTransfer(id, 10 * MB, 4 * MB), "coordinator duplicate create rejected");

    check(coord.acceptChunk(id, 0, int(4 * MB), 0), "coordinator accept 0..4MB");
    check(coord.needsCheckpoint(id, 0), "coordinator needs checkpoint at 4MB");
    check(coord.submitCheckpoint(id), "coordinator submit checkpoint");
    check(coord.waitForCompletion(3000), "coordinator wait completion");
    check(coord.pumpCompletions() == 1, "coordinator pump applies 1");
    check(coord.snapshot(id).durableOffset == 4 * MB && coord.snapshot(id).acceptedOffset == 4 * MB,
          "coordinator durable 4MB accepted 4MB");

    check(coord.acceptChunk(id, 4 * MB, int(4 * MB), 10), "coordinator accept 4..8MB");
    check(coord.submitCheckpoint(id), "coordinator submit checkpoint at 8MB (epoch 0)");
    check(coord.simulateDisconnect(id), "coordinator simulate disconnect");
    check(coord.snapshot(id).epoch == 1, "coordinator epoch bumped to 1");
    check(coord.snapshot(id).acceptedOffset == 4 * MB && coord.snapshot(id).durableOffset == 4 * MB,
          "coordinator accepted rolled back to durable after disconnect");
    check(coord.waitForCompletion(3000), "coordinator stale completion arrived");
    check(coord.pumpCompletions() == 0, "coordinator stale completion not applied");
    check(coord.staleDropped() == 1, "coordinator staleDropped == 1");
    check(coord.snapshot(id).durableOffset == 4 * MB, "coordinator durable stays 4MB after stale drop");

    check(coord.acceptChunk(id, 4 * MB, int(4 * MB), 20), "coordinator resume upload 4..8MB");
    check(coord.needsCheckpoint(id, 20), "coordinator needs checkpoint after resume");
    check(coord.submitCheckpoint(id), "coordinator submit checkpoint epoch 1");
    check(coord.waitForCompletion(3000), "coordinator wait completion epoch 1");
    check(coord.pumpCompletions() == 1, "coordinator pump applies epoch 1");
    check(coord.snapshot(id).durableOffset == 8 * MB && coord.snapshot(id).epoch == 1,
          "coordinator durable 8MB epoch 1");

    check(coord.acceptChunk(id, 8 * MB, int(2 * MB), 5000), "coordinator accept tail 2MB");
    check(coord.needsCheckpoint(id, 5000), "coordinator tail needs checkpoint by time threshold");
    check(coord.submitCheckpoint(id), "coordinator submit final checkpoint");
    check(coord.waitForCompletion(3000), "coordinator wait final completion");
    check(coord.pumpCompletions() == 1, "coordinator pump applies final");
    check(coord.snapshot(id).durableOffset == 10 * MB && coord.snapshot(id).complete,
          "coordinator durable 10MB complete");

    check(!coord.acceptChunk(QStringLiteral("no-such"), 0, 10), "coordinator unknown transfer rejected");
    ex.shutdown();
}

/* ======================== 10. MySQL 仓储 ======================== */

static void testRepository()
{
    // 连接参数可用环境变量覆盖，默认本机 MySQL：用户 root / 密码 123456 / 库 clouddrive_demo
    const QString host = qEnvironmentVariable("DESIGNCORE_MYSQL_HOST", QStringLiteral("127.0.0.1"));
    int port = qEnvironmentVariableIntValue("DESIGNCORE_MYSQL_PORT");
    if (port <= 0) port = 3306;
    const QString user = qEnvironmentVariable("DESIGNCORE_MYSQL_USER", QStringLiteral("root"));
    const QString pwd = qEnvironmentVariable("DESIGNCORE_MYSQL_PWD", QStringLiteral("123456"));
    const QString dbName = qEnvironmentVariable("DESIGNCORE_MYSQL_DB", QStringLiteral("clouddrive_demo"));

    QString err;
    check(MetadataRepository::ensureDatabase(host, port, user, pwd, dbName, &err),
          "ensureDatabase clouddrive_demo");
    if (!err.isEmpty() && g_failed > 0) {
        std::printf("       detail: %s\n", err.toUtf8().constData());
    }

    MetadataRepository repo;
    const bool opened = repo.open(host, port, user, pwd, dbName, &err);
    check(opened, "open clouddrive_demo");
    if (!opened) {
        std::printf("       detail: %s\n", err.toUtf8().constData());
        return;
    }
    check(repo.resetSchema(&err), "reset schema");
    check(repo.ensureSchema(&err), "ensure schema idempotent");

    const qint64 now = 1000;

    // ---- 用户 ----
    const PasswordRecord alicePwd = PasswordHasher::hash(QStringLiteral("alice-pwd"), 20000);
    int aliceId = -1;
    check(repo.createUser(QStringLiteral("alice"), alicePwd.salt, alicePwd.iterations, alicePwd.key,
                          20 * MB, now, &aliceId).ok() && aliceId > 0,
          "createUser alice");
    check(repo.createUser(QStringLiteral("alice"), alicePwd.salt, alicePwd.iterations, alicePwd.key,
                          20 * MB, now).status == RepoResult::Conflict,
          "createUser duplicate -> Conflict");

    int foundId = -1, foundIter = 0;
    QByteArray foundSalt, foundKey;
    qint64 foundQuota = 0, foundUsed = -1;
    check(repo.findUserByName(QStringLiteral("alice"), &foundId, &foundSalt, &foundIter, &foundKey,
                              &foundQuota, &foundUsed).ok()
              && foundId == aliceId && foundIter == 20000 && foundQuota == 20 * MB && foundUsed == 0,
          "findUserByName alice");
    PasswordRecord storedPwd;
    storedPwd.salt = foundSalt;
    storedPwd.iterations = foundIter;
    storedPwd.key = foundKey;
    check(PasswordHasher::verify(QStringLiteral("alice-pwd"), storedPwd), "stored pbkdf2 verifies");
    check(repo.findUserByName(QStringLiteral("nobody"), &foundId, nullptr, nullptr, nullptr, nullptr, nullptr).status
              == RepoResult::NotFound,
          "findUserByName missing -> NotFound");

    const PasswordRecord bobPwd = PasswordHasher::hash(QStringLiteral("bob-pwd"), 20000);
    int bobId = -1;
    check(repo.createUser(QStringLiteral("bob"), bobPwd.salt, bobPwd.iterations, bobPwd.key,
                          20 * MB, now, &bobId).ok(),
          "createUser bob");

    // ---- 会话 ----
    const QByteArray tokenHash = sha256(QByteArray("token-abc"));
    check(repo.createSession(aliceId, tokenHash, 5000, now).ok(), "createSession alice");
    check(repo.createSession(aliceId, tokenHash, 5000, now).status == RepoResult::Conflict,
          "createSession duplicate -> Conflict");
    int sessUser = -1;
    qint64 sessExpiry = 0;
    bool sessRevoked = true;
    check(repo.findSession(tokenHash, &sessUser, &sessExpiry, &sessRevoked).ok()
              && sessUser == aliceId && sessExpiry == 5000 && !sessRevoked,
          "findSession alice");
    check(repo.findSession(sha256(QByteArray("missing")), nullptr, nullptr, nullptr).status
              == RepoResult::NotFound,
          "findSession missing -> NotFound");

    // ---- 上传会话 + finalize ----
    const QByteArray parentId(16, '\0');
    QTemporaryDir tmpDir;
    BlobStore store(tmpDir.path());
    const QByteArray contentA = makeContent(1000000, 1);
    const QByteArray shaA = sha256(contentA);
    const qint64 sizeA = contentA.size();

    const QByteArray txA = randomBytes(16);
    UploadSessionRow rowA;
    const RepoResult beginA = repo.beginUpload(txA, aliceId, parentId, QStringLiteral("report.pdf"),
                                               normalizeNameKey(QStringLiteral("report.pdf")), shaA, sizeA, 256 * 1024,
                                               kConflictReject, 100000, QStringLiteral("staging/txA"), now, &rowA);
    if (!beginA.ok() || rowA.version != 0 || rowA.state != kUploadStateActive) {
        std::printf("       beginUpload detail: status=%s detail=[%s] version=%d state=%d\n",
                    RepoResult::statusName(beginA.status), beginA.detail.toUtf8().constData(),
                    rowA.version, rowA.state);
    }
    check(beginA.ok() && rowA.version == 0 && rowA.state == kUploadStateActive,
          "beginUpload txA ok version 0");
    UploadSessionRow rowA2;
    check(repo.beginUpload(txA, aliceId, parentId, QStringLiteral("report.pdf"),
                           normalizeNameKey(QStringLiteral("report.pdf")), shaA, sizeA, 256 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txA"), now, &rowA2).ok(),
          "beginUpload idempotent retry ok");
    check(repo.beginUpload(txA, aliceId, parentId, QStringLiteral("other.pdf"),
                           normalizeNameKey(QStringLiteral("other.pdf")), shaA, sizeA, 256 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txA"), now).status
              == RepoResult::Conflict,
          "beginUpload same transferId different params -> Conflict");
    check(repo.beginUpload(randomBytes(16), aliceId, parentId, QStringLiteral("huge.bin"),
                           normalizeNameKey(QStringLiteral("huge.bin")), sha256(QByteArray("huge")),
                           30 * MB, 4 * MB, kConflictReject, 100000, QStringLiteral("staging/huge"),
                           now).status == RepoResult::QuotaExceeded,
          "beginUpload over quota -> QuotaExceeded");

    int newVersion = -1;
    check(repo.checkpoint(txA, aliceId, 0, 400000, 400000, 2000, &newVersion).ok() && newVersion == 1,
          "checkpoint #1 ok -> version 1");
    check(repo.checkpoint(txA, aliceId, 0, 400000, 400000, 2000).status == RepoResult::StaleVersion,
          "checkpoint stale version -> StaleVersion");
    check(repo.checkpoint(txA, aliceId, 1, 300000, 300000, 2000).status == RepoResult::Conflict,
          "checkpoint regress accepted -> Conflict");
    check(repo.checkpoint(txA, aliceId, 1, 400000, 500000, 2000).status == RepoResult::Conflict,
          "checkpoint durable > accepted -> Conflict");

    QByteArray blobIdEarly, fileIdEarly;
    check(repo.finalizeUpload(txA, aliceId, 1, shaA, sizeA, QStringLiteral("blobs/demo/early"), 3000,
                              &blobIdEarly, &fileIdEarly).status == RepoResult::Conflict,
          "finalize before all accepted -> Conflict");

    check(repo.checkpoint(txA, aliceId, 1, sizeA, sizeA, 3000, &newVersion).ok() && newVersion == 2,
          "checkpoint #2 ok -> version 2");

    // 发布真实 blob 到临时 BlobStore，验证孤儿对账
    const QString stagingKeyA = QString::fromLatin1(txA.toHex());
    QString storeKeyA;
    check(store.writeStaging(stagingKeyA, 0, contentA), "blob store write staging A");
    check(store.finalize(stagingKeyA, shaA, sizeA, &storeKeyA, &err), "blob store finalize A");

    QStringList referenced;
    check(repo.listReferencedStorageKeys(&referenced).ok() && referenced.isEmpty(),
          "no referenced blobs before finalize");
    QSet<QString> refBefore;
    for (int i = 0; i < referenced.size(); ++i) refBefore.insert(referenced.at(i));
    const QStringList orphansBefore = store.findOrphans(refBefore);
    check(orphansBefore.size() == 1 && orphansBefore.at(0) == storeKeyA,
          "published blob without DB row detected as orphan");

    QByteArray blobIdA, fileIdA;
    QString resultNameA;
    check(repo.finalizeUpload(txA, aliceId, 2, shaA, sizeA, storeKeyA, 3000, &blobIdA, &fileIdA, &resultNameA).ok()
              && blobIdA.size() == 16 && fileIdA.size() == 16 && resultNameA == QStringLiteral("report.pdf"),
          "finalize txA ok");

    BlobRecord blobRec;
    check(repo.findBlobByHash(shaA, sizeA, &blobRec).ok() && blobRec.id == blobIdA
              && blobRec.storageKey == storeKeyA,
          "findBlobByHash hits finalized blob");
    FileEntryRecord fe;
    check(repo.findFileEntry(aliceId, parentId, normalizeNameKey(QStringLiteral("report.pdf")), &fe).ok()
              && fe.id == fileIdA && fe.blobId == blobIdA && fe.sizeBytes == sizeA,
          "findFileEntry report.pdf");
    int blobCount = -1;
    check(repo.countBlobsByHash(shaA, sizeA, &blobCount).ok() && blobCount == 1, "exactly 1 blob row");
    qint64 usedAlice = -1;
    check(repo.userUsedBytes(aliceId, &usedAlice).ok() && usedAlice == sizeA, "alice used_bytes == sizeA");

    // 孤儿对账：入库后不再有孤儿
    check(repo.listReferencedStorageKeys(&referenced).ok() && referenced.size() == 1
              && referenced.at(0) == storeKeyA,
          "referenced storage keys contains storeKeyA");
    QSet<QString> refSet;
    for (int i = 0; i < referenced.size(); ++i) refSet.insert(referenced.at(i));
    check(store.findOrphans(refSet).isEmpty(), "no orphan after DB finalize");

    // 重复 finalize 幂等：直接返回第一次结果，不重复计费/建条目
    QByteArray blobIdAgain, fileIdAgain;
    QString nameAgain;
    check(repo.finalizeUpload(txA, aliceId, 999, shaA, sizeA, storeKeyA, 4000, &blobIdAgain, &fileIdAgain, &nameAgain).ok()
              && blobIdAgain == blobIdA && fileIdAgain == fileIdA && nameAgain == QStringLiteral("report.pdf"),
          "duplicate finalize returns same result (idempotent)");
    check(repo.countBlobsByHash(shaA, sizeA, &blobCount).ok() && blobCount == 1, "duplicate finalize keeps 1 blob");
    check(repo.userUsedBytes(aliceId, &usedAlice).ok() && usedAlice == sizeA, "duplicate finalize does not double-charge");
    UploadSessionRow rowDone;
    check(repo.beginUpload(txA, aliceId, parentId, QStringLiteral("report.pdf"),
                           normalizeNameKey(QStringLiteral("report.pdf")), shaA, sizeA, 256 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txA"), now, &rowDone).ok()
              && rowDone.state == kUploadStateCompleted && rowDone.resultBlobId == blobIdA
              && rowDone.resultFileId == fileIdA && rowDone.resultName == QStringLiteral("report.pdf"),
          "completed session visible via idempotent beginUpload");

    // 第二用户上传同内容：共享同一 blob（只 1 条 blobs 记录、2 条 file_entries）
    const QByteArray txA2 = randomBytes(16);
    check(repo.beginUpload(txA2, bobId, parentId, QStringLiteral("copy.pdf"),
                           normalizeNameKey(QStringLiteral("copy.pdf")), shaA, sizeA, 256 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txA2"), now).ok(),
          "bob beginUpload same content");
    check(repo.checkpoint(txA2, bobId, 0, sizeA, sizeA, 2000, &newVersion).ok() && newVersion == 1,
          "bob checkpoint ok");
    check(store.writeStaging(QStringLiteral("bobKey"), 0, contentA), "bob write staging same content");
    QString storeKeyBob;
    check(store.finalize(QStringLiteral("bobKey"), shaA, sizeA, &storeKeyBob, &err)
              && storeKeyBob == storeKeyA,
          "bob finalize reuses same content address");
    QByteArray blobIdB2, fileIdB2;
    check(repo.finalizeUpload(txA2, bobId, 1, shaA, sizeA, storeKeyBob, 3000, &blobIdB2, &fileIdB2).ok()
              && blobIdB2 == blobIdA && fileIdB2 != fileIdA,
          "bob finalize shares blob, new file entry");
    check(repo.countBlobsByHash(shaA, sizeA, &blobCount).ok() && blobCount == 1, "shared content keeps 1 blob row");
    FileEntryRecord bobFe;
    check(repo.findFileEntry(bobId, parentId, normalizeNameKey(QStringLiteral("copy.pdf")), &bobFe).ok()
              && bobFe.blobId == blobIdA && bobFe.id == fileIdB2,
          "bob file entry points to shared blob");
    FileEntryRecord aliceFeCheck;
    check(repo.findFileEntry(aliceId, parentId, normalizeNameKey(QStringLiteral("report.pdf")), &aliceFeCheck).ok()
              && aliceFeCheck.blobId == blobIdA,
          "alice entry untouched after bob upload");
    check(repo.listReferencedStorageKeys(&referenced).ok() && referenced.size() == 1,
          "still only 1 referenced storage key");

    // ---- 同名冲突策略 ----
    const QByteArray contentB = makeContent(800000, 2);
    const QByteArray shaB = sha256(contentB);
    const qint64 sizeB = contentB.size();
    const QByteArray contentC = makeContent(600000, 3);
    const QByteArray shaC = sha256(contentC);
    const qint64 sizeC = contentC.size();

    // Reject
    const QByteArray txC = randomBytes(16);
    check(repo.beginUpload(txC, aliceId, parentId, QStringLiteral("report.pdf"),
                           normalizeNameKey(QStringLiteral("report.pdf")), shaB, sizeB, 256 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txC"), now).ok(),
          "beginUpload txC reject policy");
    check(repo.checkpoint(txC, aliceId, 0, sizeB, sizeB, 2000, &newVersion).ok(), "txC checkpoint ok");
    check(repo.finalizeUpload(txC, aliceId, newVersion, shaB, sizeB, QStringLiteral("blobs/demo/b"), 3000).status
              == RepoResult::Conflict,
          "finalize same name with Reject -> Conflict");
    check(repo.findFileEntry(aliceId, parentId, normalizeNameKey(QStringLiteral("report.pdf")), &fe).ok()
              && fe.blobId == blobIdA && fe.sizeBytes == sizeA,
          "Reject keeps original entry");
    check(repo.findBlobByHash(shaB, sizeB, &blobRec).status == RepoResult::NotFound,
          "Reject rolled back blob row");

    // Replace
    const QByteArray txD = randomBytes(16);
    check(repo.beginUpload(txD, aliceId, parentId, QStringLiteral("report.pdf"),
                           normalizeNameKey(QStringLiteral("report.pdf")), shaB, sizeB, 256 * 1024,
                           kConflictReplace, 100000, QStringLiteral("staging/txD"), now).ok(),
          "beginUpload txD replace policy");
    check(repo.checkpoint(txD, aliceId, 0, sizeB, sizeB, 2000, &newVersion).ok(), "txD checkpoint ok");
    QByteArray blobIdB, fileIdD;
    check(repo.finalizeUpload(txD, aliceId, newVersion, shaB, sizeB, QStringLiteral("blobs/demo/b"), 3000,
                              &blobIdB, &fileIdD).ok()
              && fileIdD == fileIdA && blobIdB != blobIdA,
          "finalize same name with Replace updates existing entry");
    check(repo.findFileEntry(aliceId, parentId, normalizeNameKey(QStringLiteral("report.pdf")), &fe).ok()
              && fe.blobId == blobIdB && fe.sizeBytes == sizeB && fe.id == fileIdA,
          "Replace changed entry blob to new content");
    check(repo.userUsedBytes(aliceId, &usedAlice).ok() && usedAlice == sizeB,
          "Replace adjusts used_bytes by size delta");

    // KeepBoth
    const QByteArray txE = randomBytes(16);
    check(repo.beginUpload(txE, aliceId, parentId, QStringLiteral("report.pdf"),
                           normalizeNameKey(QStringLiteral("report.pdf")), shaC, sizeC, 256 * 1024,
                           kConflictKeepBoth, 100000, QStringLiteral("staging/txE"), now).ok(),
          "beginUpload txE keep-both policy");
    check(repo.checkpoint(txE, aliceId, 0, sizeC, sizeC, 2000, &newVersion).ok(), "txE checkpoint ok");
    QString keepName1;
    check(repo.finalizeUpload(txE, aliceId, newVersion, shaC, sizeC, QStringLiteral("blobs/demo/c"), 3000,
                              nullptr, nullptr, &keepName1).ok()
              && keepName1 == QStringLiteral("report(1).pdf"),
          "KeepBoth creates report(1).pdf");
    FileEntryRecord keepFe1;
    check(repo.findFileEntry(aliceId, parentId, normalizeNameKey(QStringLiteral("report(1).pdf")), &keepFe1).ok()
              && keepFe1.sizeBytes == sizeC,
          "KeepBoth entry exists with new name");
    check(repo.userUsedBytes(aliceId, &usedAlice).ok() && usedAlice == sizeB + sizeC,
          "KeepBoth charges full size");

    const QByteArray txF = randomBytes(16);
    check(repo.beginUpload(txF, aliceId, parentId, QStringLiteral("report.pdf"),
                           normalizeNameKey(QStringLiteral("report.pdf")), shaC, sizeC, 256 * 1024,
                           kConflictKeepBoth, 100000, QStringLiteral("staging/txF"), now).ok(),
          "beginUpload txF keep-both policy");
    check(repo.checkpoint(txF, aliceId, 0, sizeC, sizeC, 2000, &newVersion).ok(), "txF checkpoint ok");
    QString keepName2;
    check(repo.finalizeUpload(txF, aliceId, newVersion, shaC, sizeC, QStringLiteral("blobs/demo/c"), 3000,
                              nullptr, nullptr, &keepName2).ok()
              && keepName2 == QStringLiteral("report(2).pdf"),
          "second KeepBoth creates report(2).pdf");
    check(repo.userUsedBytes(aliceId, &usedAlice).ok() && usedAlice == sizeB + 2 * sizeC,
          "second KeepBoth charges full size");
    check(repo.findFileEntry(aliceId, parentId, normalizeNameKey(QStringLiteral("report.pdf")), &fe).ok()
              && fe.blobId == blobIdB,
          "original name still points to replaced blob");

    // ---- finalize 阶段配额终检 ----
    const PasswordRecord carolPwd = PasswordHasher::hash(QStringLiteral("carol-pwd"), 20000);
    int carolId = -1;
    check(repo.createUser(QStringLiteral("carol"), carolPwd.salt, carolPwd.iterations, carolPwd.key,
                          2000000, now, &carolId).ok(),
          "createUser carol quota 2MB");
    const QByteArray contentG = makeContent(1500000, 4);
    const QByteArray shaG = sha256(contentG);
    const QByteArray contentH = makeContent(1500000, 5);
    const QByteArray shaH = sha256(contentH);
    const QByteArray txG = randomBytes(16);
    const QByteArray txH = randomBytes(16);
    check(repo.beginUpload(txG, carolId, parentId, QStringLiteral("g.bin"),
                           normalizeNameKey(QStringLiteral("g.bin")), shaG, 1500000, 512 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txG"), now).ok(),
          "carol beginUpload G ok");
    check(repo.beginUpload(txH, carolId, parentId, QStringLiteral("h.bin"),
                           normalizeNameKey(QStringLiteral("h.bin")), shaH, 1500000, 512 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txH"), now).ok(),
          "carol beginUpload H ok before quota consumed");
    check(repo.checkpoint(txG, carolId, 0, 1500000, 1500000, 2000, &newVersion).ok(), "carol G checkpoint ok");
    check(repo.finalizeUpload(txG, carolId, newVersion, shaG, 1500000, QStringLiteral("blobs/demo/g"), 3000).ok(),
          "carol finalize G ok");
    check(repo.checkpoint(txH, carolId, 0, 1500000, 1500000, 2000, &newVersion).ok(), "carol H checkpoint ok");
    check(repo.finalizeUpload(txH, carolId, newVersion, shaH, 1500000, QStringLiteral("blobs/demo/h"), 3000).status
              == RepoResult::QuotaExceeded,
          "carol finalize H over quota -> QuotaExceeded");
    qint64 usedCarol = -1;
    check(repo.userUsedBytes(carolId, &usedCarol).ok() && usedCarol == 1500000,
          "carol used_bytes unchanged after failed finalize");
    check(repo.findFileEntry(carolId, parentId, normalizeNameKey(QStringLiteral("h.bin")), &fe).status
              == RepoResult::NotFound,
          "carol h.bin not created after QuotaExceeded");
    check(repo.countBlobsByHash(shaH, 1500000, &blobCount).ok() && blobCount == 0,
          "carol H blob row rolled back");
    check(repo.beginUpload(randomBytes(16), carolId, parentId, QStringLiteral("i.bin"),
                           normalizeNameKey(QStringLiteral("i.bin")), shaH, 3000000, 512 * 1024,
                           kConflictReject, 100000, QStringLiteral("staging/txI"), now).status
              == RepoResult::QuotaExceeded,
          "carol beginUpload over remaining quota -> QuotaExceeded");

    repo.close();
    check(!repo.isOpen(), "repo close");
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    std::printf("==== DesignCore self-test ====\n");
    testFrameCodec();
    testSecurity();
    testProofService();
    testProgressCreditQueue();
    testDrr();
    testBlobStore();
    testStorageExecutor();
    testStateMachine();
    testCoordinator();
    testRepository();

    std::printf("==== Summary: %d passed, %d failed ====\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}