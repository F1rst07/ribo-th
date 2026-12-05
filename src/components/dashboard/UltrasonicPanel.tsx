"use client";

import React, { useEffect, useRef, useState } from "react";
import { Radio } from "lucide-react";
import styles from "./dashboard.module.css";
import type { OperationModeType } from "./OperationMode";

type Language = "th" | "en";

export interface UltrasonicTelemetry {
  status?: "live" | "waiting" | "stale";
  fl: number | null;
  sl: number | null;
  fr: number | null;
  sr: number | null;
  rl: number | null;
  rr: number | null;
  auto?: boolean;
  avoiding?: boolean;
  observedAt?: number;
}

interface UltrasonicPanelProps {
  boardIp: string;
  isConnected: boolean;
  isDemoMode: boolean;
  mode: OperationModeType;
  lang: Language;
}

interface SensorSpec {
  key: "fl" | "fr" | "sl" | "sr" | "rl" | "rr";
  labelTh: string;
  labelEn: string;
  pins: string;
  limitCm: number;
}

const SENSOR_SPECS: SensorSpec[] = [
  { key: "fl", labelTh: "หน้าซ้าย", labelEn: "Front Left", pins: "D2 / D3", limitCm: 18 },
  { key: "fr", labelTh: "หน้าขวา", labelEn: "Front Right", pins: "D6 / D7", limitCm: 18 },
  { key: "sl", labelTh: "ข้างซ้าย", labelEn: "Side Left", pins: "D4 / D5", limitCm: 22 },
  { key: "sr", labelTh: "ข้างขวา", labelEn: "Side Right", pins: "A0 / A1", limitCm: 22 },
  { key: "rl", labelTh: "หลังซ้าย", labelEn: "Rear Left", pins: "A2 / A3", limitCm: 15 },
  { key: "rr", labelTh: "หลังขวา", labelEn: "Rear Right", pins: "A4 / A5", limitCm: 15 },
];

const DEMO_READINGS: UltrasonicTelemetry = {
  status: "live",
  fl: 62.4,
  fr: 58.1,
  sl: 38.5,
  sr: 41.2,
  rl: 74.0,
  rr: 69.8,
  auto: false,
  avoiding: false,
};

function getTone(value: number | null, limitCm: number): "danger" | "warn" | "safe" | "clear" {
  if (value === null) return "clear";
  if (value < limitCm) return "danger";
  if (value < limitCm + 8) return "warn";
  return "safe";
}

export const UltrasonicPanel: React.FC<UltrasonicPanelProps> = ({
  boardIp,
  isConnected,
  isDemoMode,
  mode,
  lang,
}) => {
  const [telemetry, setTelemetry] = useState<UltrasonicTelemetry | null>(null);
  const inFlightRef = useRef(false);

  useEffect(() => {
    if (!isConnected) {
      setTelemetry(null);
      return;
    }
    if (isDemoMode) {
      setTelemetry({ ...DEMO_READINGS, auto: mode === "auto" });
      return;
    }

    let cancelled = false;
    const poll = async () => {
      if (inFlightRef.current || !boardIp.trim()) return;
      inFlightRef.current = true;
      try {
        const resp = await fetch(`/api/arduino/status?ip=${encodeURIComponent(boardIp)}`, {
          cache: "no-store",
          signal: AbortSignal.timeout(1800),
        });
        if (!resp.ok || cancelled) return;
        const data = (await resp.json()) as { ultrasonic?: UltrasonicTelemetry };
        if (!cancelled && data.ultrasonic) {
          setTelemetry(data.ultrasonic);
        }
      } catch {
        // Ignore transient poll timeout
      } finally {
        inFlightRef.current = false;
      }
    };

    void poll();
    const timer = setInterval(poll, 450);
    return () => {
      cancelled = true;
      clearInterval(timer);
    };
  }, [boardIp, isConnected, isDemoMode, mode]);

  const isLive = telemetry?.status === "live";
  const isAvoiding = Boolean(telemetry?.avoiding && mode === "auto");

  const statusText = isAvoiding
    ? lang === "th"
      ? "กำลังหลบสิ่งกีดขวาง"
      : "AVOIDING"
    : mode === "auto"
      ? lang === "th"
        ? "AUTO • ทำงานอัตโนมัติ"
        : "AUTO • ACTIVE"
      : lang === "th"
        ? "MANUAL • ดูระยะอย่างเดียว"
        : "MANUAL • MONITOR ONLY";

  return (
    <section className={styles.card} aria-label={lang === "th" ? "ระยะเซ็นเซอร์อัลตราโซนิก" : "Ultrasonic Sensors"}>
      <div className={styles.head}>
        <h2 style={{ display: "flex", alignItems: "center", gap: 8 }}>
          <Radio size={17} color="#ffcc00" />
          <span>{lang === "th" ? "ระยะอัลตราโซนิก 6 ทิศทาง" : "6-Way Ultrasonic Distance"}</span>
        </h2>
        <span
          className={`${styles.pill} ${
            isAvoiding ? styles.usPillWarn : mode === "auto" && isLive ? styles.usPillActive : ""
          }`}
        >
          {statusText}
        </span>
      </div>

      <div className={styles.usGrid}>
        {SENSOR_SPECS.map((spec) => {
          const val = telemetry ? telemetry[spec.key] : null;
          const tone = getTone(val, spec.limitCm);
          const barPct = val === null ? 100 : Math.max(6, Math.min(100, Math.round((val / 100) * 100)));

          return (
            <div
              key={spec.key}
              className={`${styles.usCell} ${
                tone === "danger"
                  ? styles.usCellDanger
                  : tone === "warn"
                    ? styles.usCellWarn
                    : tone === "safe"
                      ? styles.usCellSafe
                      : ""
              }`}
            >
              <div className={styles.usCellTop}>
                <span className={styles.usLabel}>{lang === "th" ? spec.labelTh : spec.labelEn}</span>
                <span className={styles.usPins}>{spec.pins}</span>
              </div>
              <div className={styles.usValueRow}>
                <strong className={styles.usValue}>
                  {val === null ? (isLive ? "> 100 cm" : "-- cm") : `${val.toFixed(1)} cm`}
                </strong>
                <span className={styles.usLimit}>
                  {lang === "th" ? `หลบ < ${spec.limitCm}` : `< ${spec.limitCm} cm`}
                </span>
              </div>
              <div className={styles.usBarTrack} aria-hidden="true">
                <div className={styles.usBarFill} style={{ width: `${barPct}%` }} />
              </div>
            </div>
          );
        })}
      </div>
    </section>
  );
};
