/*
 * 把 MLX90642 热成像帧叠加到照片上（OpenCV C++ 版）
 *
 * 叠加规则与 overlay_thermal.py 完全一致：
 *   - 温度低的像素几乎透明（只留极淡的暗红）
 *   - 温度越高，红色越强、越不透明（热的地方"发红"）
 *
 * 温度场从 doc/tools/frame_sample.txt 读取（24 行 × 32 个 float，无效像素 nan），
 * 这个文件由 overlay_thermal.py 导出——两版用同一份输入，结果可比。
 * 接真机后把这个文件替换成实际读到的 32×24 帧即可（单位 °C）。
 *
 * 编译（仓库根目录，系统 OpenCV 4.x）：
 *   g++ -O2 -std=c++17 -Wall -Wextra doc/tools/overlay_thermal.cpp -o /tmp/overlay_cpp \
 *       $(pkg-config --cflags --libs opencv4)
 * 或者：
 *   cmake -S doc/tools -B /tmp/o431_tools_build -DCMAKE_BUILD_TYPE=Release
 *   cmake --build /tmp/o431_tools_build -j
 *
 * 运行（仓库根目录）：
 *   /tmp/overlay_cpp        # 默认读写 doc/ 下的文件
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr int kCols = 32;
constexpr int kRows = 24;

/* 与 overlay_thermal.py 一致的参数 */
constexpr float kAlphaMin = 0.02f;
constexpr float kAlphaMax = 0.95f;
constexpr float kAlphaGamma = 1.6f;
constexpr float kBlurSigma = 1.2f;

constexpr const char *kSrc = "doc/test.png";
constexpr const char *kField = "doc/tools/frame_sample.txt";
constexpr const char *kOut = "doc/test_thermal_overlay_cpp.png";
constexpr const char *kOutCmp = "doc/test_thermal_compare_cpp.png";

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

void require(bool cond, const std::string &msg)
{
	if (!cond) {
		throw std::runtime_error(msg);
	}
}

/* ---------- 读 32x24 温度场（°C，nan = 无效像素） ---------- */
cv::Mat loadField(const std::string &path)
{
	std::ifstream in(path);

	require(in.good(), "读不到温度场文件: " + path);

	cv::Mat field(kRows, kCols, CV_32F);

	for (int r = 0; r < kRows; ++r) {
		for (int c = 0; c < kCols; ++c) {
			std::string tok;

			require(static_cast<bool>(in >> tok), "温度场数据不足: " + path);
			field.at<float>(r, c) =
				(tok == "nan" || tok == "NaN" || tok == "NAN") ? kNaN
									      : std::stof(tok);
		}
	}

	return field;
}

/* ---------- 温度 -> 0..1（无效像素按最冷处理 = 不叠加） ---------- */
cv::Mat normalizeField(const cv::Mat &field, float &tMin, float &tMax)
{
	float lo = std::numeric_limits<float>::max();
	float hi = std::numeric_limits<float>::lowest();

	for (int r = 0; r < field.rows; ++r) {
		for (int c = 0; c < field.cols; ++c) {
			const float v = field.at<float>(r, c);

			if (std::isnan(v)) {
				continue;
			}
			lo = std::min(lo, v);
			hi = std::max(hi, v);
		}
	}
	require(hi > lo, "温度场没有有效像素");

	tMin = lo;
	tMax = hi;

	const float inv = 1.0f / std::max(1e-6f, hi - lo);
	cv::Mat t(field.size(), CV_32F);

	for (int r = 0; r < t.rows; ++r) {
		const float *vp = field.ptr<float>(r);
		float *tp = t.ptr<float>(r);

		for (int c = 0; c < t.cols; ++c) {
			const float v = vp[c];

			tp[c] = std::isnan(v) ? 0.0f : std::min(1.0f, std::max(0.0f, (v - lo) * inv));
		}
	}

	return t;
}

/* ---------- 合成叠加结果 ---------- */
cv::Mat compose(const cv::Mat &base, cv::Mat &tBig)
{
	const int w = base.cols;
	const int h = base.rows;
	cv::Mat out(h, w, CV_8UC3);

	for (int y = 0; y < h; ++y) {
		const cv::Vec3b *bp = base.ptr<cv::Vec3b>(y);
		const float *tp = tBig.ptr<float>(y);
		cv::Vec3b *op = out.ptr<cv::Vec3b>(y);

		for (int x = 0; x < w; ++x) {
			const float t = tp[x];
			const float a = kAlphaMin + (kAlphaMax - kAlphaMin) * std::pow(t, kAlphaGamma);

			/* 叠加色（BGR）：低=暗红，高=亮橙红 */
			const float cb = 30.0f + 10.0f * t;
			const float cg = 8.0f + 110.0f * std::pow(t, 1.8f);
			const float cr = 90.0f + 165.0f * t;

			cv::Vec3b px;

			px[0] = cv::saturate_cast<uchar>(bp[x][0] * (1.0f - a) + cb * a);
			px[1] = cv::saturate_cast<uchar>(bp[x][1] * (1.0f - a) + cg * a);
			px[2] = cv::saturate_cast<uchar>(bp[x][2] * (1.0f - a) + cr * a);
			op[x] = px;
		}
	}

	return out;
}

/* ---------- 对比图（原图 | 叠加，2x 放大 + 底部色标） ---------- */
void saveCompare(const cv::Mat &base, const cv::Mat &out, float tMin, float tMax)
{
	const int gap = 8;
	const int w = base.cols;
	const int h = base.rows;

	cv::Mat canvas(h, w * 2 + gap, CV_8UC3, cv::Scalar(255, 255, 255));

	base.copyTo(canvas(cv::Rect(0, 0, w, h)));
	out.copyTo(canvas(cv::Rect(w + gap, 0, w, h)));

	cv::Mat big;

	cv::resize(canvas, big, cv::Size(), 2.0, 2.0, cv::INTER_CUBIC);

	cv::putText(big, "original", cv::Point(16, 34), cv::FONT_HERSHEY_SIMPLEX, 0.9,
		    cv::Scalar(40, 40, 40), 2, cv::LINE_AA);
	cv::putText(big, "thermal overlay (low=transparent, hot=red)",
		    cv::Point((w + gap) * 2 + 16, 34), cv::FONT_HERSHEY_SIMPLEX, 0.62,
		    cv::Scalar(40, 40, 40), 2, cv::LINE_AA);

	cv::Mat ramp(big.rows + 56, big.cols, CV_8UC3, cv::Scalar(255, 255, 255));

	big.copyTo(ramp(cv::Rect(0, 0, big.cols, big.rows)));

	const int y0 = big.rows + 6;

	for (int i = 0; i < ramp.cols; ++i) {
		const float t = static_cast<float>(i) / static_cast<float>(ramp.cols - 1);
		const float a = kAlphaMin + (kAlphaMax - kAlphaMin) * std::pow(t, kAlphaGamma);
		const float cb = 30.0f + 10.0f * t;
		const float cg = 8.0f + 110.0f * std::pow(t, 1.8f);
		const float cr = 90.0f + 165.0f * t;

		for (int y = y0; y < y0 + 14; ++y) {
			cv::Vec3b &px = ramp.at<cv::Vec3b>(y, i);

			px[0] = cv::saturate_cast<uchar>(255.0f * (1.0f - a) + cb * a);
			px[1] = cv::saturate_cast<uchar>(255.0f * (1.0f - a) + cg * a);
			px[2] = cv::saturate_cast<uchar>(255.0f * (1.0f - a) + cr * a);
		}
	}

	char buf[128];

	std::snprintf(buf, sizeof(buf), "%.1fC  transparent", static_cast<double>(tMin));
	cv::putText(ramp, buf, cv::Point(16, y0 + 32), cv::FONT_HERSHEY_SIMPLEX, 0.5,
		    cv::Scalar(60, 60, 60), 1, cv::LINE_AA);
	std::snprintf(buf, sizeof(buf), "%.1fC  red / opaque", static_cast<double>(tMax));
	cv::putText(ramp, buf, cv::Point(ramp.cols - 250, y0 + 32), cv::FONT_HERSHEY_SIMPLEX, 0.5,
		    cv::Scalar(60, 60, 60), 1, cv::LINE_AA);

	cv::imwrite(kOutCmp, ramp);
	std::printf("写出 %s\n", kOutCmp);
}

/* ---------- 自检：温度分位 -> 平均改动单调递增；最热区变红 ---------- */
void selfCheck(const cv::Mat &base, const cv::Mat &out, const cv::Mat &tBig, float tMin,
	       float tMax)
{
	const int w = base.cols;
	const int h = base.rows;

	struct Bin {
		double sumAlpha = 0.0;
		double sumDiff = 0.0;
		long count = 0;
	} bins[4];

	std::vector<float> all;

	all.reserve(static_cast<size_t>(w) * static_cast<size_t>(h));

	double alphaSum = 0.0;

	for (int y = 0; y < h; ++y) {
		const cv::Vec3b *bp = base.ptr<cv::Vec3b>(y);
		const cv::Vec3b *op = out.ptr<cv::Vec3b>(y);
		const float *tp = tBig.ptr<float>(y);

		for (int x = 0; x < w; ++x) {
			const float t = tp[x];
			const float a = kAlphaMin + (kAlphaMax - kAlphaMin) * std::pow(t, kAlphaGamma);
			const double diff = (std::abs(bp[x][0] - op[x][0]) +
					     std::abs(bp[x][1] - op[x][1]) +
					     std::abs(bp[x][2] - op[x][2])) / 3.0;

			int bin = static_cast<int>(t * 4.0f);

			if (bin > 3) {
				bin = 3;
			}
			bins[bin].sumAlpha += a;
			bins[bin].sumDiff += diff;
			bins[bin].count++;
			alphaSum += a;
			all.push_back(t);
		}
	}

	std::printf("温度分位 -> 平均 |变化|：\n");

	double last = -1.0;
	bool mono = true;

	for (int i = 0; i < 4; ++i) {
		const double alpha = bins[i].count ? bins[i].sumAlpha / bins[i].count : 0.0;
		const double diff = bins[i].count ? bins[i].sumDiff / bins[i].count : 0.0;
		const float lo = tMin + (tMax - tMin) * (i / 4.0f);
		const float hi = tMin + (tMax - tMin) * ((i + 1) / 4.0f);

		std::printf("  Q%d [%.2f,%.2f) temp=%5.1f~%5.1fC  alpha~%.3f  |diff|=%5.1f\n",
			    i + 1, i / 4.0, (i + 1) / 4.0, static_cast<double>(lo),
			    static_cast<double>(hi), alpha, diff);
		if (diff < last) {
			mono = false;
		}
		last = diff;
	}

	std::printf("单调递增（低温柔和 -> 高温强烈）: %s\n", mono ? "OK" : "!! 不单调");

	/* 最热 5%：R 明显上升、B 不上升 */
	std::vector<float> sorted = all;

	std::sort(sorted.begin(), sorted.end());

	const float thr = sorted[static_cast<size_t>(0.95 * (sorted.size() - 1))];
	double drSum = 0.0;
	double dbSum = 0.0;
	long hotCount = 0;

	for (int y = 0; y < h; ++y) {
		const cv::Vec3b *bp = base.ptr<cv::Vec3b>(y);
		const cv::Vec3b *op = out.ptr<cv::Vec3b>(y);
		const float *tp = tBig.ptr<float>(y);

		for (int x = 0; x < w; ++x) {
			if (tp[x] >= thr) {
				drSum += static_cast<double>(op[x][2]) - bp[x][2];
				dbSum += static_cast<double>(op[x][0]) - bp[x][0];
				hotCount++;
			}
		}
	}

	const double dr = hotCount ? drSum / hotCount : 0.0;
	const double db = hotCount ? dbSum / hotCount : 0.0;

	std::printf("最热 5%% 像素：R 平均 +%.1f，B 平均 %+.1f\n", dr, db);

	require(mono, "温度 -> 效果 不单调");
	require(dr > 20.0 && db < 5.0, "高温区域没有明显变红");
	std::printf("效果自检通过\n");
}

} /* namespace */

int main()
{
	try {
		const cv::Mat base = cv::imread(kSrc, cv::IMREAD_COLOR);

		require(!base.empty(), std::string("读不到原图: ") + kSrc);
		std::printf("原图 %dx%d\n", base.cols, base.rows);

		cv::Mat field = loadField(kField);
		float tMin = 0.0f;
		float tMax = 0.0f;
		cv::Mat t = normalizeField(field, tMin, tMax);

		/* 放大到原图（双线性）+ 轻微高斯模糊，模拟低分辨率热像仪 */
		cv::Mat tBig;

		cv::resize(t, tBig, cv::Size(base.cols, base.rows), 0.0, 0.0, cv::INTER_LINEAR);

		const double sigma = std::max(0.8, static_cast<double>(kBlurSigma) * base.cols / 320.0);

		cv::GaussianBlur(tBig, tBig, cv::Size(0, 0), sigma, sigma);
		cv::max(tBig, 0.0f, tBig);
		cv::min(tBig, 1.0f, tBig);

		int invalid = 0;

		for (int r = 0; r < field.rows; ++r) {
			for (int c = 0; c < field.cols; ++c) {
				if (std::isnan(field.at<float>(r, c))) {
					invalid++;
				}
			}
		}

		std::printf("温度范围 %.1f ~ %.1f °C（无效像素 %d 个）\n", static_cast<double>(tMin),
			    static_cast<double>(tMax), invalid);

		const cv::Mat out = compose(base, tBig);

		require(cv::imwrite(kOut, out), std::string("写不出 ") + kOut);
		std::printf("写出 %s\n", kOut);

		saveCompare(base, out, tMin, tMax);
		selfCheck(base, out, tBig, tMin, tMax);
		return 0;
	} catch (const std::exception &e) {
		std::fprintf(stderr, "错误: %s\n", e.what());
		return 1;
	}
}
