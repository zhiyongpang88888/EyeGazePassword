// tests/selftest.cpp —— 离线自测：不依赖摄像头，验证密码哈希、锁定逻辑、固定阈值映射、
// 标定分类器（合成数据）、九宫格乱序、凝视选择器的防重复触发。
#include "Sha256.h"
#include "PasswordGate.h"
#include "GazeMapper.h"
#include "Keypad.h"
#include "TwoStepKeypad.h"
#include "DwellSelector.h"
#include <iostream>
#include <random>
#include <fstream>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#endif

static int fails = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::cout << "  [FAIL] " << msg << "\n"; fails++; } else std::cout << "  [ok]   " << msg << "\n"; } while (0)

int main() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::cout << "== 1. SHA-256 标准测试向量 ==\n";
    CHECK(sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "sha256(\"\")");
    CHECK(sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256(\"abc\")");
    CHECK(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "sha256(56 字节跨块)");
    CHECK(sha256_hex(std::string(1000, 'a')) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3", "sha256(1000 个 a，跨 16 个分组)");

    std::cout << "== 2. 密码门控：加盐哈希 + 锁定 ==\n";
    PasswordGate g;
    std::string err;
    CHECK(g.open("selftest_passwd.txt", "1234", err), "首次打开生成密码文件");
    {
        std::ifstream f("selftest_passwd.txt"); std::string all((std::istreambuf_iterator<char>(f)), {});
        CHECK(all.find("1234") == std::string::npos, "密码文件不含明文 1234");
        CHECK(PasswordGate::hashPin("aabb", "1234") != PasswordGate::hashPin("ccdd", "1234"), "不同盐得到不同哈希");
    }
    long long t = 100000;
    for (int i = 0; i < 3; i++) CHECK(g.pushDigit(1, t) == PasswordGate::INPUTTING, std::string("输入第 ") + std::to_string(i + 1) + " 位");
    CHECK(g.pushDigit(1, t) == PasswordGate::WRONG, "第 4 位输完自动校验：1111 → WRONG");
    CHECK(g.pushDigit(1, t) == PasswordGate::INPUTTING, "满 4 位后再输入被忽略");
    g.reset();
    CHECK(g.pushDigit(1, t) == PasswordGate::INPUTTING && g.pushDigit(2, t) == PasswordGate::INPUTTING &&
          g.pushDigit(3, t) == PasswordGate::INPUTTING && g.pushDigit(4, t) == PasswordGate::GRANTED, "输入 1234 → GRANTED");
    for (int i = 0; i < 5; i++) {
        g.reset();
        g.pushDigit(9, t); g.pushDigit(9, t); g.pushDigit(9, t);
        PasswordGate::Status s = g.pushDigit(9, t);
        if (i < 4) CHECK(s == PasswordGate::WRONG, std::string("第 ") + std::to_string(i + 1) + " 次输错 → WRONG");
        else CHECK(s == PasswordGate::WRONG && g.locked(t), "第 5 次输错 → WRONG 并锁定");
    }
    CHECK(g.pushDigit(1, t) == PasswordGate::LOCKED, "锁定期间输入被拒绝");
    CHECK(g.lockRemainingMs(t + 10000) == 20000, "锁定剩余时间计算正确");
    CHECK(g.pushDigit(1, t + 30001) == PasswordGate::INPUTTING, "锁定期满后恢复输入");
    CHECK(g.changePin("5678", err), "修改密码为 5678");
    g.reset();
    g.pushDigit(5, t); g.pushDigit(6, t); g.pushDigit(7, t);
    CHECK(g.pushDigit(8, t) == PasswordGate::GRANTED, "新密码 5678 生效");
    g.reset(); g.pushDigit(1, t); g.pushDigit(2, t); g.pushDigit(3, t);
    CHECK(g.pushDigit(4, t) == PasswordGate::WRONG, "旧密码 1234 失效");
    CHECK(!g.changePin("12a4", err), "拒绝非法密码格式");
    std::remove("selftest_passwd.txt");

    std::cout << "== 3. 固定阈值映射（V1） ==\n";
    FixedThresholdMapper fx;
    for (int i = 0; i < 200; i++) fx.observe(-0.5f, -0.5f);
    for (int i = 0; i < 200; i++) fx.observe(0.5f, 0.5f);
    CHECK(fx.cellOf(-0.45f, -0.45f) == 0, "(-0.45,-0.45) → 左上格 0");
    CHECK(fx.cellOf(0.45f, -0.45f) == 2, "(0.45,-0.45) → 右上格 2");
    CHECK(fx.cellOf(0.0f, 0.0f) == 4, "(0,0) → 中心格 4");
    CHECK(fx.cellOf(0.45f, 0.45f) == 8, "(0.45,0.45) → 右下格 8");
    CHECK(fx.cellOf(0.1f, -0.1f) == 4, "(0.1,-0.1) 在死区内 → 中心格 4（V1 缺陷：格间小偏移都会落到中心）");

    std::cout << "== 4. 标定分类器（E1，合成数据） ==\n";
    CalibratedMapper cm;
    std::mt19937 rng(42);
    double step = 0.12, noise = 0.02;
    for (int k = 0; k < 9; k++) {
        std::normal_distribution<double> nd(0, noise);
        std::vector<cv::Point2f> s;
        float cx = ((k % 3) - 1) * step, cy = ((k / 3) - 1) * step;
        for (int i = 0; i < 40; i++) s.push_back(cv::Point2f((float)(cx + nd(rng)), (float)(cy + nd(rng))));
        cm.setSamples(k, s);
    }
    CHECK(cm.validCount() == 9, "9 个标定点全部有效");
    int ok = 0;
    for (int k = 0; k < 9; k++) if (cm.cellOf(((k % 3) - 1) * step, ((k / 3) - 1) * step) == k) ok++;
    CHECK(ok == 9, "9 个格心全部分类正确");
    CHECK(cm.leaveOneOutAccuracy() > 0.95, "留一法正确率 > 95%");
    int sep = 0, pairs = 0;
    double r = cm.separationRatio(&sep, &pairs);
    CHECK(sep == pairs, std::string("可分度：相邻对全部可分 (min ratio=") + std::to_string(r).substr(0, 5) + ")");
    float d = 0;
    CHECK(cm.cellOf(0.5f, 0.5f, &d) == -1 && d > 3.5f, "远离所有格心 → -1（待机区），距离超阈值");
    cm.maxDist = 2.5;    // 把阈值收紧到 2.5σ
    CHECK(cm.cellOf(0.06f, 0.0f, &d) == -1, "两格正中间（距两侧约 3σ）在 2.5σ 阈值下 → -1（待机区）");
    cm.maxDist = 3.5;
    CHECK(cm.save("selftest_calib.txt"), "保存标定文件");
    CalibratedMapper cm2;
    CHECK(cm2.load("selftest_calib.txt") && cm2.cellOf(-step, -step) == 0, "重新加载后分类结果一致");
    std::remove("selftest_calib.txt");

    std::cout << "== 5. 九宫格乱序（E5 防肩窥） ==\n";
    Keypad kp;
    kp.layout(cv::Size(640, 480));
    std::array<int, 9> before = kp.digitAt;
    kp.scramble(rng);
    bool permOk = true; bool changed = false;
    for (int d = 1; d <= 9; d++) { int c = 0; for (int k = 0; k < 9; k++) if (kp.digitAt[k] == d) c++; if (c != 1) permOk = false; }
    for (int k = 0; k < 9; k++) if (kp.digitAt[k] != before[k]) changed = true;
    CHECK(permOk && changed, "乱序后仍是 1~9 的排列，且顺序已改变");
    CHECK(kp.cellAt(kp.cellRect(8).tl() + cv::Point(5, 5)) == 8, "坐标→格号换算正确");
    CHECK(kp.cellAt({0, 0}) == -1, "键盘外坐标 → -1");

    std::cout << "== 6. 凝视选择器（E4 防重复触发 / 眨眼确认） ==\n";
    DwellSelector ds;
    float p; int c;
    long long now = 0;
    int hits = 0;
    for (now = 0; now < 3000; now += 33) if (ds.update(3, false, now, &p, &c) == 3) hits++;
    CHECK(hits == 1, "持续凝视同一格 3 秒只触发 1 次（长凝视防重复）");
    ds.reset();
    hits = 0;
    for (now = 0; now < 100; now += 33) ds.update(3, false, now, &p, &c);
    for (now = 100; now < 200; now += 33) ds.update(5, false, now, &p, &c);   // 抖到别的格
    for (now = 200; now < 1100; now += 33) if (ds.update(3, false, now, &p, &c) == 3) hits++;
    CHECK(hits == 0, "凝视中途抖到别的格，计时被重置（迟滞防抖）");
    ds.reset();
    ds.confirmMode = 1;
    hits = 0;
    for (now = 0; now < 1200; now += 33) if (ds.update(2, false, now, &p, &c) == 2) hits++;
    CHECK(hits == 0 && ds.isCandidate(), "眨眼模式：凝视满 1 秒只进入候选，不触发");
    CHECK(ds.update(2, true, now, &p, &c) == 2, "候选状态下眨眼 → 触发");
    CHECK(ds.update(2, false, now + 33, &p, &c) == -1, "触发后不重复");
    ds.reset(); ds.confirmMode = 1;
    hits = 0;
    for (now = 0; now < 4500; now += 33) if (ds.update(6, false, now, &p, &c) == 6) hits++;
    CHECK(hits == 0 && !ds.isCandidate(), "候选后 2.5 秒不眨眼 → 自动取消，不触发");

    std::cout << "== 7. V1 固定阈值 vs V2 标定分类器（蒙特卡洛仿真） ==\n";
    // 模拟：9 个格心在 gaze 平面上按 step 间隔排列，每个格心附近产生高斯抖动的样本，比较两种映射器的分类正确率。
    for (double warm : {0.13, 0.35}) {          // warm = 用户“热身”时看到的最远位置（决定 V1 的自动量程）
        FixedThresholdMapper fx2;
        for (int i = 0; i < 300; i++) { fx2.observe((float)warm, (float)warm); fx2.observe((float)-warm, (float)-warm); }
        CalibratedMapper cm3;
        std::normal_distribution<double> nd(0, 0.03);
        for (int k = 0; k < 9; k++) {
            std::vector<cv::Point2f> s;
            for (int i = 0; i < 40; i++) s.push_back(cv::Point2f((float)(((k % 3) - 1) * step + nd(rng)), (float)(((k / 3) - 1) * step + nd(rng))));
            cm3.setSamples(k, s);
        }
        int okF = 0, okC = 0, n = 0;
        for (int k = 0; k < 9; k++)
            for (int i = 0; i < 200; i++) {
                float x = (float)(((k % 3) - 1) * step + nd(rng)), y = (float)(((k / 3) - 1) * step + nd(rng));
                n++;
                if (fx2.cellOf(x, y) == k) okF++;
                if (cm3.cellOf(x, y) == k) okC++;
            }
        std::cout << cv::format("  热身量程 ±%.2f（格心间距 %.2f）：V1 固定阈值 %.1f%%   V2 标定分类 %.1f%%\n",
                                warm, step, 100.0 * okF / n, 100.0 * okC / n);
        if (warm < 0.2) CHECK(okF > n * 9 / 10, "量程恰好匹配时 V1 也能工作");
        else CHECK(okF < n / 2 && okC > n * 9 / 10, "量程偏大后 V1 正确率跌破 50%，V2 基本不受影响");
    }

    std::cout << "== 8. 两步选择键盘：条带分类器 / 时间投票 / 坐标换算 ==\n";
    {
        BandMapper bm;
        std::normal_distribution<double> nd(0, 0.02);
        for (int k = 0; k < 3; k++) {
            std::vector<cv::Point2f> sr, sc;
            for (int i = 0; i < 40; i++) sr.push_back(cv::Point2f((float)nd(rng), (float)((k - 1) * 0.12 + nd(rng))));
            for (int i = 0; i < 40; i++) sc.push_back(cv::Point2f((float)((k - 1) * 0.12 + nd(rng)), (float)nd(rng)));
            CHECK(bm.setSamples(true, k, sr) && bm.setSamples(false, k, sc), std::string("条带 ") + std::to_string(k) + " 样本写入");
        }
        CHECK(bm.ready(), "行、列 3 条带全部就绪");
        float mg = 0;
        CHECK(bm.rowOf(0.f, -0.12f, &mg) == 0 && bm.rowOf(0.f, 0.f) == 1 && bm.rowOf(0.f, 0.12f) == 2, "行分类：上/中/下 正确");
        CHECK(bm.colOf(-0.12f, 0.f) == 0 && bm.colOf(0.f, 0.f) == 1 && bm.colOf(0.12f, 0.f) == 2, "列分类：左/中/右 正确");
        CHECK(bm.rowOf(0.f, 0.06f, &mg) == -1, "正好落在两条带中间 → -1（模糊区，不猜）");
        CHECK(bm.rowOf(0.f, 0.9f) == -1, "视线远离所有条带 → -1");
        int sepR = 0, totR = 0;
        double rR = bm.separation(true, &sepR, &totR);
        CHECK(sepR == totR && totR == 2, std::string("行方向相邻条带可分 (min ratio=") + std::to_string(rR).substr(0, 5) + ")");
        CHECK(bm.save("selftest_band.txt"), "保存条带标定");
        BandMapper bm2;
        CHECK(bm2.load("selftest_band.txt") && bm2.rowOf(0.f, 0.12f) == 2 && bm2.colOf(-0.12f, 0.f) == 0, "重新加载后分类一致");
        std::remove("selftest_band.txt");

        // 由九点标定推导（没有单独做条带标定时的兜底）
        BandMapper bm3;
        bm3.deriveFrom(cm);
        CHECK(bm3.ready() && bm3.rowOf(-0.12f, -0.12f) == 0 && bm3.colOf(0.12f, 0.12f) == 2, "由九点标定推导出的条带分类器可用");

        // 时间投票
        VoteFilter vf;
        vf.window = 9; vf.minRatio = 0.6;
        for (int v : {1, 1, 2, 1, 1, 2, 1, 1, 1}) vf.push(v);
        float ratio = 0;
        CHECK(vf.value(&ratio) == 1 && ratio > 0.7f, "9 帧里 7 帧投 1 → 输出 1（多数票）");
        for (int v : {0, 1, 2, 0, 1, 2, 0, 1, 2}) vf.push(v);
        CHECK(vf.value() == -1, "三路各 3 票 → -1（不稳定，不触发）");
        vf.clear();
        for (int i = 0; i < 20; i++) vf.push(2);
        CHECK(vf.size() == 9 && vf.value() == 2, "窗口只保留最近 9 帧");
        for (int i = 0; i < 8; i++) vf.push(-1);
        CHECK(vf.value() == -1, "丢检帧过多 → -1");

        // 条带坐标换算（鼠标对照输入）
        TwoStepKeypad two;
        cv::Size fs(640, 480);
        CHECK(two.bandAt(fs, TwoStepKeypad::ROW, {100, 60}) == 0, "第 1 步：上方点击 → 行 0");
        CHECK(two.bandAt(fs, TwoStepKeypad::ROW, {600, 420}) == 2, "第 1 步：下方点击 → 行 2");
        CHECK(two.bandAt(fs, TwoStepKeypad::COL, {10, 200}) == 0 && two.bandAt(fs, TwoStepKeypad::COL, {630, 200}) == 2, "第 2 步：左/右点击 → 列 0/2");
        CHECK(two.bandAt(fs, TwoStepKeypad::ROW, {100, 5}) == -1, "HUD 区域点击 → -1");
        // 行 + 列 → 格
        Keypad kp2;
        int cell = 1 * 3 + 2;
        CHECK(kp2.digitOf(cell) == 6, "第 2 行第 3 列 → 数字 6（行优先编号）");
    }

    std::cout << "== 9. 两步选择 + 时间投票 vs 九宫格直接选择（蒙特卡洛仿真） ==\n";
    {
        // 模型：gaze = 屏幕归一化坐标 + 高斯噪声。640x480 画面下：
        //   九宫格单格间距：x 方向 112px/640 = 0.175，y 方向 112px/480 = 0.233
        //   两步键盘条带间距：列 213px/640 = 0.333（画面全宽），行 134px/480 = 0.279
        // 取实测那种“左右分不清”的情形：σx 明显大于 σy。
        const double dx9 = 0.175, dy9 = 0.233, dx2 = 0.333, dy2 = 0.279;
        const int N = 20000;
        for (double sigX : {0.05, 0.08}) {
            const double sigY = 0.03;
            std::normal_distribution<double> nx(0, sigX), ny(0, sigY);
            int ok9 = 0, ok2 = 0, ok2v = 0, n = 0;
            for (int k = 0; k < 9; k++) {
                double cx = ((k % 3) - 1) * dx9, cy = ((k / 3) - 1) * dy9;
                double cx2 = ((k % 3) - 1) * dx2, cy2 = ((k / 3) - 1) * dy2;
                for (int i = 0; i < N / 9; i++) {
                    n++;
                    // 九宫格：2 维 9 类最近质心
                    double gx = cx + nx(rng), gy = cy + ny(rng);
                    int best = 0; double bd = 1e9;
                    for (int m = 0; m < 9; m++) {
                        double d = std::hypot(gx - ((m % 3) - 1) * dx9, gy - ((m / 3) - 1) * dy9);
                        if (d < bd) { bd = d; best = m; }
                    }
                    if (best == k) ok9++;
                    // 两步：先按 y 选行、再按 x 选列（目标更大，间距更远）
                    double gx2 = cx2 + nx(rng), gy2 = cy2 + ny(rng);
                    int row = (gy2 < -dy2 / 2) ? 0 : (gy2 > dy2 / 2 ? 2 : 1);
                    int col = (gx2 < -dx2 / 2) ? 0 : (gx2 > dx2 / 2 ? 2 : 1);
                    if (row * 3 + col == k) ok2++;
                    // 两步 + 9 帧多数投票（每步独立投 9 帧，最高票需 >= 60% 才输出，否则判为不稳定）
                    int cr[3] = {0, 0, 0}, cc[3] = {0, 0, 0};
                    for (int f = 0; f < 9; f++) {
                        double fx = cx2 + nx(rng), fy = cy2 + ny(rng);
                        cr[(fy < -dy2 / 2) ? 0 : (fy > dy2 / 2 ? 2 : 1)]++;
                        cc[(fx < -dx2 / 2) ? 0 : (fx > dx2 / 2 ? 2 : 1)]++;
                    }
                    int rowV = -1, colV = -1;
                    for (int m = 0; m < 3; m++) {
                        if (cr[m] >= 6) rowV = m;
                        if (cc[m] >= 6) colV = m;
                    }
                    if (rowV >= 0 && colV >= 0 && rowV * 3 + colV == k) ok2v++;
                }
            }
            double p9 = (double)ok9 / n, p2 = (double)ok2 / n, p2v = (double)ok2v / n;
            std::cout << cv::format("  σx=%.2f σy=%.2f：单次选格正确率  九宫格 %.1f%%   两步 %.1f%%   两步+投票 %.1f%%\n",
                                    sigX, sigY, p9 * 100, p2 * 100, p2v * 100);
            std::cout << cv::format("      4 位密码一次输对概率：九宫格 %.1f%%   两步+投票 %.1f%%\n",
                                    std::pow(p9, 4) * 100, std::pow(p2v, 4) * 100);
            CHECK(p2 > p9, "两步选择单次正确率高于九宫格");
            CHECK(p2v >= p2, "叠加时间投票后不劣于不投票");
            if (sigX > 0.06) CHECK(std::pow(p2v, 4) > std::pow(p9, 4) * 2, "噪声大时 4 位密码一次输对概率至少翻倍");
        }
    }

    std::cout << "== 10. 头动融合：列方向“瞳孔 x + 鼻尖偏移”加权（标定自动学权重） ==\n";
    {
        std::mt19937 rng(20261231);
        std::normal_distribution<double> nd(0, 1.0);
        // 场景还原实测：瞳孔 x 三列质心挤在一起（σ 大于间距），左右几乎分不开；
        // 而转头带来的鼻尖偏移 hx 三列分得很开。融合后列分类应显著变好。
        const double gxCenter[3] = { -0.04, 0.0, 0.04 };   // 瞳孔 x：间距 0.04，σ=0.05 → 不可分
        const double hxCenter[3] = { -0.45, 0.0, 0.45 };   // 头动：间距 0.45，σ=0.08 → 完全可分
        std::vector<std::vector<cv::Point2f>> gbuf(3);
        std::vector<std::vector<float>> hbuf(3);
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < 30; i++) {
                gbuf[k].push_back({ (float)(gxCenter[k] + 0.05 * nd(rng)), 0.f });
                hbuf[k].push_back((float)(hxCenter[k] + 0.08 * nd(rng)));
            }
        BandMapper bm;
        bm.minMargin = 0.35; bm.maxDist = 4.0;
        bool fused = bm.fuseCols(gbuf, hbuf);
        CHECK(fused && bm.fusedCols, "头动融合启用（Fisher 权重自动学得）");
        CHECK(bm.headWeight > 0.5, "瞳孔 x 不可分时权重自动偏向头动（w>0.5）");
        int ok = 0;
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < 30; i++)
                if (bm.colOf(gbuf[k][i].x, 0.f, hbuf[k][i], nullptr) == k) ok++;
        CHECK(ok >= 85, "融合特征列分类 90 试 ≥85 对（纯瞳孔 x 时几乎不可能）");
        // 对照：同样样本不融合（纯 gx），分类应很差
        BandMapper bmPure;
        for (int k = 0; k < 3; k++) bmPure.setSamples(false, k, gbuf[k]);
        int okPure = 0;
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < 30; i++)
                if (bmPure.colOf(gbuf[k][i].x, 0.f, nullptr) == k) okPure++;
        CHECK(ok > okPure + 30, "融合列分类显著优于纯瞳孔 x（差距 >30/90）");
        // 存盘/读盘：v2 带 fuse 行（真实标定流程中行标定也已完成，这里补齐行样本）
        for (int k = 0; k < 3; k++) {
            std::vector<cv::Point2f> rs;
            for (int i = 0; i < 30; i++) rs.push_back({ 0.f, (float)((0.30 * (k - 1)) + 0.03 * nd(rng)) });
            bm.setSamples(true, k, rs);
        }
        bm.save("selftest_band_fused.txt");
        BandMapper bm2;
        CHECK(bm2.load("selftest_band_fused.txt") && bm2.fusedCols, "v2 标定文件含融合参数，读盘后融合保持");
        CHECK(std::fabs(bm2.headWeight - bm.headWeight) < 1e-5, "头动权重存取一致");
        // 旧版 v1 文件（无 fuse 行）：可读，融合自动关闭，纯瞳孔分类仍可用
        {
            std::ofstream f("selftest_band_v1.txt");
            f << "# EyeGazePassword band calibration v1\n";
            for (int k = 0; k < 3; k++) f << "row " << k << " 1 30 " << (0.28 * (k - 1)) << " 0.03\n";
            for (int k = 0; k < 3; k++) f << "col " << k << " 1 30 " << (0.05 * (k - 1)) << " 0.05\n";
        }
        BandMapper bm3;
        CHECK(bm3.load("selftest_band_v1.txt") && !bm3.fusedCols, "旧版 v1 文件兼容：可读且融合自动关闭");
        CHECK(bm3.colOf(0.05f, 0.f, nullptr) == 2, "v1 文件读入后纯瞳孔列分类仍可用");
        // 头动样本太少 → 拒绝融合，退回纯瞳孔
        BandMapper bm4;
        std::vector<std::vector<float>> hbufShort(3);
        CHECK(!bm4.fuseCols(gbuf, hbufShort) && !bm4.fusedCols, "头动样本不足 → 不融合，保持纯瞳孔");
    }

    std::cout << (fails ? "\nSELFTEST FAILED: " : "\nSELFTEST PASSED. failures=") << fails << "\n";
    return fails ? 1 : 0;
}
