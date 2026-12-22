/*
 This file is part of Darling.

 Copyright (C) 2019 Lubos Dolezel

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef COREAUDIO_TIMELINE_H
#define COREAUDIO_TIMELINE_H
#include <algorithm>
#include <cmath>
#include <cstdint>

// Relates a device's sample clock to host time. Every I/O cycle reports when a
// sample position is presented (or was captured); a second-order delay-locked
// loop removes the measurement jitter. An error too large to be jitter is a
// break in the stream: the line re-anchors and counts a discontinuity instead
// of bending the clock to hide it.
class Timeline
{
public:
	Timeline(double sampleRate, double hostFrequency)
	: m_nominal(hostFrequency / sampleRate), m_period(m_nominal), m_limit(hostFrequency * 0.05), m_rate(sampleRate)
	{
	}

	bool valid() const { return m_valid; }
	uint32_t discontinuities() const { return m_discontinuities; }
	// Actual host ticks per frame relative to the nominal, as in mRateScalar.
	double rateScalar() const { return m_period / m_nominal; }

	double hostForSample(double sample) const { return m_host + (sample - m_sample) * m_period; }
	double sampleForHost(double host) const { return m_sample + (host - m_host) / m_period; }

	void observe(double sample, double host)
	{
		const double frames = sample - m_sample;
		if (!m_valid)
		{
			m_valid = true;
			m_host = host;
		}
		else if (frames <= 0)
			return;
		else
		{
			const double predicted = hostForSample(sample), error = host - predicted;
			if (std::fabs(error) > m_limit)
			{
				m_discontinuities++;
				m_period = m_nominal;
				// Host time never runs backwards, even across a break.
				m_host = std::max(host, m_host + 1);
			}
			else
			{
				// 0.2 Hz loop bandwidth.
				const double w = std::min(0.5, 2 * M_PI * 0.2 * frames / m_rate);
				const double step = M_SQRT2 * w * error;
				m_host = std::max(predicted + step, m_host + frames * m_period / 2);
				m_period = std::clamp(m_period + w * w * error / frames, m_nominal * 0.99, m_nominal * 1.01);
			}
		}
		m_sample = sample;
	}
private:
	double m_nominal, m_period, m_limit, m_rate;
	double m_sample = 0, m_host = 0;
	bool m_valid = false;
	uint32_t m_discontinuities = 0;
};

#endif
