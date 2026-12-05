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
  plan?: number | null;
  dir?: number;
  observedAt?: number;
}

interface UltrasonicPanelProps {
  boardIp: string;
  isConnected: boolean;
  isDemoMode: boolean;
  mode: OperationModeType;
  lang: Language;
  onLog?: (type: "INFO" | "WARN" | "CMD" | "SUCCESS" | "ERROR", message: string) => void;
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

function describeAvoidPlan(plan: number | null | undefined, dir: number | undefined, lang: Language): string {
  switch (plan) {
    case 0:
      return lang === "th" ? "เดินหน้าเลี้ยวซ้าย" : "curve forward left";
    case 1:
      return lang === "th" ? "เดินหน้าเลี้ยวขวา" : "curve forward right";
    case 2:
      if (dir && dir < 0) return lang === "th" ? "เดินหน้าตรงแล้วเบนซ้าย" : "forward then turn left";
      if (dir && dir > 0) return lang === "th" ? "เดินหน้าตรงแล้วเบนขวา" : "forward then turn right";
      return lang === "th" ? "เดินหน้าตรงถอนตัว" : "drive straight out";
    case 3:
      return lang === "th" ? "หมุนซ้ายหลบ" : "spin left";
    case 4:
      return lang === "th" ? "หมุนขวาหลบ" : "spin right";
    case 5:
      if (dir && dir < 0) return lang === "th" ? "ถอยหลังไปทางซ้าย" : "reverse and turn left";
      if (dir && dir > 0) return lang === "th" ? "ถอยหลังไปทางขวา" : "reverse and turn right";
      return lang === "th" ? "ถอยหลังตั้งหลัก" : "reverse to clear";
    default:
      return lang === "th" ? "หลบอัตโนมัติ" : "auto avoid";
  }
}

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
  onLog,
}) => {
  const [telemetry, setTelemetry] = useState<UltrasonicTelemetry | null>(null);
  const inFlightRef = useRef(false);
  const hasLoggedReadyRef = useRef(false);
  const prevAvoidRef = useRef(false);
  const lastManualWarnAtRef = useRef(0);
  const prevModeRef = useRef<OperationModeType>(mode);

  useEffect(() => {
    if (!isConnected) {
      hasLoggedReadyRef.current = false;
      prevAvoidRef.current = false;
      return;
    }
    if (prevModeRef.current !== mode) {
      prevModeRef.current = mode;
      onLog?.(
        "INFO",
        lang === "th"
          ? mode === "auto"
            ? "อัลตราโซนิก 6 ตัว : เปิดระบบหลบสิ่งกีดขวางอัตโนมัติ"
            : "อัลตราโซนิก 6 ตัว : โหมดบังคับมือ ปิดระบบหลบสิ่งกีดขวางอัตโนมัติ"
          : mode === "auto"
            ? "Ultrasonic 6-way : Autonomous obstacle avoidance enabled"
            : "Ultrasonic 6-way : Manual mode — obstacle avoidance disabled"
      );
    }
  }, [isConnected, mode, lang, onLog]);

  useEffect(() => {
    if (!isConnected || !telemetry || telemetry.status !== "live") return;

    if (!hasLoggedReadyRef.current) {
      hasLoggedReadyRef.current = true;
      onLog?.(
        "INFO",
        lang === "th"
          ? `รับค่าระยะอัลตราโซนิก 6 ทิศทางแล้ว (${mode === "auto" ? "โหมดอัตโนมัติ : พร้อมหลบ" : "โหมดบังคับมือ : ดูระยะอย่างเดียว"})`
          : `Ultrasonic telemetry active (${mode === "auto" ? "AUTO avoidance ready" : "MANUAL monitor only"})`
      );
    }

    const nearSensors = SENSOR_SPECS.filter((s) => {
      const v = telemetry[s.key];
      return v !== null && v < s.limitCm;
    });
    const avoidingNow = Boolean(telemetry.avoiding && mode === "auto");

    if (avoidingNow && !prevAvoidRef.current) {
      prevAvoidRef.current = true;
      const nearest = nearSensors
        .map((s) => `${lang === "th" ? s.labelTh : s.labelEn} ${(telemetry[s.key] as number).toFixed(1)} cm`)
        .join(", ");
      const actionDesc = describeAvoidPlan(telemetry.plan, telemetry.dir, lang);
      onLog?.(
        "WARN",
        lang === "th"
          ? `[ULTRASONIC] พบสิ่งกีดขวาง${nearest ? ` (${nearest})` : ""} → กำลังหลบอัตโนมัติ(${actionDesc})`
          : `[ULTRASONIC] Obstacle detected${nearest ? ` (${nearest})` : ""} → Avoiding (${actionDesc})`
      );
    } else if (!avoidingNow && prevAvoidRef.current) {
      prevAvoidRef.current = false;
      onLog?.(
        "SUCCESS",
        lang === "th"
          ? "[ULTRASONIC] หลบสิ่งกีดขวางพ้นระยะปลอดภัยแล้ว — หยุดรอรับคำสั่งต่อไป"
          : "[ULTRASONIC] Obstacle cleared — Waiting for next command"
      );
    } else if (mode === "manual" && nearSensors.length > 0) {
      const now = Date.now();
      if (now - lastManualWarnAtRef.current >= 6000) {
        lastManualWarnAtRef.current = now;
        const nearest = nearSensors
          .map((s) => `${lang === "th" ? s.labelTh : s.labelEn} ${(telemetry[s.key] as number).toFixed(1)} cm`)
          .join(", ");
        onLog?.(
          "WARN",
          lang === "th"
            ? `[ULTRASONIC] วัตถุเข้าใกล้ระยะเตือน : ${nearest} (โหมดบังคับมือ)`
            : `[ULTRASONIC] Proximity alert : ${nearest} (Manual mode)`
        );
      }
    }
  }, [isConnected, telemetry, mode, lang, onLog]);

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
    const timer = setInterval(poll, 250);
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
                  {val === null ? (isLive ? "> 150 cm" : "-- cm") : `${val.toFixed(1)} cm`}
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
