#include "aparatos.h"
#include <QMutexLocker>
#include <algorithm>
#include <cmath>

void Colchon::meter(const QByteArray &pcm)
{
    const QMutexLocker c(&m_mu);
    const auto *s = reinterpret_cast<const qint16 *>(pcm.constData());
    for (qsizetype i = 0, n = pcm.size() / 4; i < n; ++i, ++m_w)
        for (int k = 0; k < 2; ++k) m_b[size_t((m_w % Tam) * 2 + k)] = float(s[i * 2 + k]) / 32768;
}

void Colchon::sacar(float *sale, int n)
{
    const QMutexLocker c(&m_mu);
    m_reloj += n;
    std::fill(sale, sale + n * 2, 0.f);
    qint64 hay = m_w - m_r;
    if (hay > m_meta + 9600) { m_r = m_w - m_meta; m_fr = 0; hay = m_meta; }
    if (!m_suena && hay >= m_meta) { m_suena = true; m_media = double(hay); }
    if (m_suena && hay < n + 8) { m_suena = false; m_vacio = m_reloj; return; }
    if (!m_suena) return;
    // If it came back right away it was a network hiccup; otherwise playback stopped and it doesn't count
    if (m_vacio >= 0 && m_reloj - m_vacio < 48000 * 4 / 10) { ++m_cortes; m_meta = std::min(7200, m_meta + 720); }
    m_vacio = -1;
    m_media += (double(hay) - m_media) * .01;
    const double e = m_media - m_meta, v = e > 960 ? 1.004 : e < -960 ? .996 : 1;
    if (v == 1) m_fr = 0;
    for (int i = 0; i < n; ++i) {
        for (int k = 0; k < 2; ++k) {
            const float a = m_b[size_t((m_r % Tam) * 2 + k)], b = m_b[size_t(((m_r + 1) % Tam) * 2 + k)];
            sale[i * 2 + k] = a + (b - a) * float(m_fr);
        }
        m_fr += v;
        const auto q = qint64(m_fr);
        m_r += q;
        m_fr -= double(q);
    }
}

Colchon::Medida Colchon::medida() const { const QMutexLocker c(&m_mu); return {m_cortes, m_media / 48, m_meta / 48.}; }
