/* KAMPFER WING // SECTOR-Z — Low-Poly 3D Starfox Renderer + WebAudio Synth
 * Zero CDN dependencies. Reads live 60 FPS fixed-point state directly from docs/starfox.wasm.
 */
(function () {
  const THEMES = {
    mecha: {
      skyTop: "#060b18", skyBot: "#12213d", grid: "#1e4b7a", horizon: "#38bdf8",
      arwingMain: "#e2e8f0", arwingWing: "#2563eb", arwingAccent: "#f97316",
      laser: "#38bdf8", enemy1: "#ef4444", enemy2: "#f59e0b", ring: "#22c55e",
      arch: "#475569", plasma: "#fb7185", boss: "#dc2626", hud: "#38bdf8"
    },
    iron: {
      skyTop: "#0c0908", skyBot: "#261610", grid: "#7c2d12", horizon: "#f97316",
      arwingMain: "#fde68a", arwingWing: "#ea580c", arwingAccent: "#ef4444",
      laser: "#fb923c", enemy1: "#f43f5e", enemy2: "#facc15", ring: "#4ade80",
      arch: "#57534e", plasma: "#fef08a", boss: "#b91c1c", hud: "#fb923c"
    },
    swiss: {
      skyTop: "#0f172a", skyBot: "#1e293b", grid: "#334155", horizon: "#e11d48",
      arwingMain: "#ffffff", arwingWing: "#e11d48", arwingAccent: "#0ea5e9",
      laser: "#38bdf8", enemy1: "#f43f5e", enemy2: "#f59e0b", ring: "#10b981",
      arch: "#64748b", plasma: "#fda4af", boss: "#be123c", hud: "#f8fafc"
    },
    crt: {
      skyTop: "#020c06", skyBot: "#062112", grid: "#15803d", horizon: "#4ade80",
      arwingMain: "#bbf7d0", arwingWing: "#22c55e", arwingAccent: "#86efac",
      laser: "#4ade80", enemy1: "#fbbf24", enemy2: "#f87171", ring: "#34d399",
      arch: "#166534", plasma: "#fde047", boss: "#ef4444", hud: "#4ade80"
    }
  };

  function getPalette() {
    const t = document.documentElement.getAttribute("data-theme") || "mecha";
    return THEMES[t] || THEMES.mecha;
  }

  // Minimal WebAudio retro synth
  let audioCtx = null;
  let muted = false;
  function beep(freq, dur, type, vol) {
    if (muted) return;
    try {
      if (!audioCtx) audioCtx = new (window.AudioContext || window.webkitAudioContext)();
      if (audioCtx.state === "suspended") return;
      const osc = audioCtx.createOscillator();
      const g = audioCtx.createGain();
      osc.type = type || "sawtooth";
      osc.frequency.setValueAtTime(freq, audioCtx.currentTime);
      osc.frequency.exponentialRampToValueAtTime(Math.max(40, freq * 0.35), audioCtx.currentTime + dur);
      g.gain.setValueAtTime(vol || 0.05, audioCtx.currentTime);
      g.gain.exponentialRampToValueAtTime(0.001, audioCtx.currentTime + dur);
      osc.connect(g); g.connect(audioCtx.destination);
      osc.start(); osc.stop(audioCtx.currentTime + dur);
    } catch (_) {}
  }

  async function mountStarfox() {
    const canvas = document.getElementById("starfox-canvas");
    if (!canvas) return;
    const ctx = canvas.getContext("2d");
    const btnStart = document.getElementById("sf-start");
    const btnMute = document.getElementById("sf-mute");
    const hudScore = document.getElementById("sf-score");
    const hudWave = document.getElementById("sf-wave");
    const hudShield = document.getElementById("sf-shield");
    const hudBombs = document.getElementById("sf-bombs");
    const hudMode = document.getElementById("sf-mode");

    let wasm;
    try {
      const resp = await fetch("starfox.wasm");
      const bytes = await resp.arrayBuffer();
      const res = await WebAssembly.instantiate(bytes);
      wasm = res.instance.exports;
    } catch (e) {
      ctx.fillStyle = "#090d16";
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      ctx.fillStyle = "#f87171";
      ctx.font = "14px monospace";
      ctx.fillText("Failed to load starfox.wasm (serve via HTTP/Pages): " + e.message, 20, 40);
      return;
    }

    const mem64 = new BigInt64Array(wasm.memory.buffer);
    const rd = (byteOff) => Number(mem64[byteOff >> 3]);

    wasm.game_init(BigInt(Date.now() & 0x7fffffff), 1n);

    const keys = {};
    let pointerDown = false;
    window.addEventListener("keydown", (e) => {
      if (["ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight", "Space"].includes(e.code) && rd(176) === 0) {
        e.preventDefault();
      }
      keys[e.code] = true;
      if (e.code === "KeyR" && rd(168) !== 0) {
        wasm.game_init(BigInt(Date.now() & 0x7fffffff), 0n);
      }
    });
    window.addEventListener("keyup", (e) => { keys[e.code] = false; });

    canvas.addEventListener("pointerdown", () => {
      pointerDown = true;
      if (audioCtx && audioCtx.state === "suspended") audioCtx.resume();
      if (rd(176) === 1 || rd(168) !== 0) {
        wasm.game_init(BigInt(Date.now() & 0x7fffffff), 0n);
        beep(520, 0.14, "square", 0.06);
      }
    });
    window.addEventListener("pointerup", () => { pointerDown = false; });

    if (btnStart) {
      btnStart.addEventListener("click", () => {
        if (audioCtx && audioCtx.state === "suspended") audioCtx.resume();
        const isAttract = rd(176) === 1;
        if (isAttract || rd(168) !== 0) {
          wasm.game_init(BigInt(Date.now() & 0x7fffffff), 0n);
          beep(640, 0.16, "square", 0.06);
        } else {
          wasm.game_init(BigInt(Date.now() & 0x7fffffff), 1n);
        }
      });
    }
    if (btnMute) {
      btnMute.addEventListener("click", () => {
        muted = !muted;
        btnMute.textContent = muted ? "AUDIO: OFF" : "AUDIO: ON";
      });
    }

    // Starfield
    const stars = Array.from({ length: 70 }, (_, i) => ({
      x: ((i * 7919) % 1000) / 1000,
      y: ((i * 3571) % 520) / 1000,
      s: 1 + (i % 2)
    }));

    function proj(x, y, z, w, h, camX, camY) {
      const dz = Math.max(400, z);
      const f = (w * 0.72) / (dz / 1000);
      return {
        sx: w * 0.5 + ((x - camX * 0.35) / 1000) * f,
        sy: h * 0.54 - ((y - camY * 0.3) / 1000) * f,
        scale: f
      };
    }

    function poly(pts, fill, stroke) {
      ctx.beginPath();
      ctx.moveTo(pts[0][0], pts[0][1]);
      for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i][0], pts[i][1]);
      ctx.closePath();
      if (fill) { ctx.fillStyle = fill; ctx.fill(); }
      if (stroke) { ctx.strokeStyle = stroke; ctx.lineWidth = 1.3; ctx.stroke(); }
    }

    function drawArwing(px, py, pvx, pvy, rollT, rollDir, w, h, pal) {
      const p = proj(px, py, 1950, w, h, px, py);
      const bank = Math.max(-0.55, Math.min(0.55, pvx / 340));
      const spin = rollT > 0 ? (rollT / 22) * Math.PI * 2 * rollDir : 0;
      const angle = bank + spin;
      const pitch = Math.max(-18, Math.min(18, -pvy / 12));

      ctx.save();
      ctx.translate(p.sx, p.sy + pitch);
      ctx.rotate(angle);

      // Thruster glow
      const flicker = 14 + Math.random() * 14;
      poly([[-10, 14], [10, 14], [0, 14 + flicker]], pal.arwingAccent, null);
      // Left & right swept delta wings (SNES Starfox polygon style)
      poly([[-6, -18], [-64, 18], [-22, 12]], pal.arwingWing, "#0f172a");
      poly([[6, -18], [64, 18], [22, 12]], pal.arwingWing, "#0f172a");
      // Upper fuselage hull
      poly([[0, -34], [-18, 14], [0, 6]], pal.arwingMain, "#0f172a");
      poly([[0, -34], [18, 14], [0, 6]], "#cbd5e1", "#0f172a");
      // Cockpit canopy
      poly([[0, -14], [-6, 0], [6, 0]], pal.laser, "#0f172a");
      // Barrel roll shield aura
      if (rollT > 0) {
        ctx.strokeStyle = pal.laser;
        ctx.lineWidth = 2.5;
        ctx.beginPath();
        ctx.ellipse(0, 0, 68, 26, 0, 0, Math.PI * 2);
        ctx.stroke();
      }
      ctx.restore();

      // Forward targeting reticle (classic double-box Starfox crosshair)
      const r1 = proj(px, py, 9500, w, h, px, py);
      const r2 = proj(px, py, 16000, w, h, px, py);
      ctx.strokeStyle = pal.hud;
      ctx.lineWidth = 1.5;
      ctx.globalAlpha = 0.7;
      ctx.strokeRect(r1.sx - 18, r1.sy - 14, 36, 28);
      ctx.globalAlpha = 0.4;
      ctx.strokeRect(r2.sx - 11, r2.sy - 8, 22, 16);
      ctx.globalAlpha = 1;
    }

    let prevKills = 0;
    let prevFireCd = 0;

    function frame() {
      let mask = 0;
      if (keys.ArrowLeft || keys.KeyA) mask |= 1;
      if (keys.ArrowRight || keys.KeyD) mask |= 2;
      if (keys.ArrowUp || keys.KeyW) mask |= 4;
      if (keys.ArrowDown || keys.KeyS) mask |= 8;
      if (keys.Space || keys.KeyJ || pointerDown) mask |= 16;
      if (keys.ShiftLeft || keys.ShiftRight || keys.KeyZ) mask |= 32;
      if (keys.KeyE || keys.KeyK) mask |= 64;
      if (keys.KeyB || keys.KeyX) mask |= 128;

      wasm.game_tick(BigInt(mask));

      const kills = rd(216);
      const fireCd = rd(152);
      if (rd(176) === 0) {
        if (fireCd === 7 && prevFireCd < 7) beep(880, 0.06, "square", 0.03);
        if (kills > prevKills) beep(190, 0.18, "sawtooth", 0.06);
      }
      prevKills = kills;
      prevFireCd = fireCd;

      const pal = getPalette();
      const w = canvas.width;
      const h = canvas.height;
      const px = rd(104), py = rd(112), pvx = rd(120), pvy = rd(128);
      const rollT = rd(136), rollDir = rd(144);
      const scrollZ = rd(200);
      const shake = rd(192);
      const hitFlash = rd(184);
      const bombFlash = rd(232);

      ctx.save();
      if (shake > 0) {
        ctx.translate((Math.random() - 0.5) * shake * 1.4, (Math.random() - 0.5) * shake * 1.4);
      }

      // Sky gradient
      const grad = ctx.createLinearGradient(0, 0, 0, h * 0.58);
      grad.addColorStop(0, pal.skyTop);
      grad.addColorStop(1, pal.skyBot);
      ctx.fillStyle = grad;
      ctx.fillRect(0, 0, w, h);

      // Stars
      ctx.fillStyle = "#ffffff";
      for (const st of stars) {
        ctx.globalAlpha = 0.55;
        ctx.fillRect(st.x * w, st.y * h, st.s, st.s);
      }
      ctx.globalAlpha = 1;

      // Ground perspective grid (Corneria / Sector-Z canyon floor)
      const horY = h * 0.52;
      ctx.fillStyle = pal.skyTop;
      ctx.fillRect(0, horY, w, h - horY);
      ctx.strokeStyle = pal.grid;
      ctx.lineWidth = 1;
      for (let gx = -6; gx <= 6; gx++) {
        const pFar = proj(gx * 1600, -1650, 38000, w, h, px, py);
        const pNear = proj(gx * 1600, -1650, 1400, w, h, px, py);
        ctx.beginPath(); ctx.moveTo(pFar.sx, horY); ctx.lineTo(pNear.sx, pNear.sy); ctx.stroke();
      }
      const zMod = scrollZ % 2400;
      for (let gz = 1; gz <= 14; gz++) {
        const z = gz * 2400 - zMod;
        if (z < 1200) continue;
        const pL = proj(-10000, -1650, z, w, h, px, py);
        const pR = proj(10000, -1650, z, w, h, px, py);
        ctx.beginPath(); ctx.moveTo(pL.sx, pL.sy); ctx.lineTo(pR.sx, pR.sy); ctx.stroke();
      }
      // Horizon line
      ctx.strokeStyle = pal.horizon;
      ctx.lineWidth = 2;
      ctx.beginPath(); ctx.moveTo(0, horY); ctx.lineTo(w, horY); ctx.stroke();

      // Collect & depth-sort entities (painter's algorithm)
      const drawList = [];
      for (let i = 0; i < 24; i++) {
        const b = 2048 + i * 64;
        if (rd(b) === 1) {
          drawList.push({
            kind: rd(b + 8), x: rd(b + 16), y: rd(b + 24), z: rd(b + 32), hp: rd(b + 56)
          });
        }
      }
      drawList.sort((a, b) => b.z - a.z);

      for (const e of drawList) {
        const p = proj(e.x, e.y, e.z, w, h, px, py);
        const sz = Math.max(3, p.scale * 0.42);
        if (e.kind === 4) {
          // Canyon Arch
          const pL = proj(e.x - 1600, -1650, e.z, w, h, px, py);
          const pR = proj(e.x + 1600, -1650, e.z, w, h, px, py);
          const pTL = proj(e.x - 1200, 1450, e.z, w, h, px, py);
          const pTR = proj(e.x + 1200, 1450, e.z, w, h, px, py);
          ctx.strokeStyle = pal.arch;
          ctx.lineWidth = Math.max(2, p.scale * 0.14);
          ctx.beginPath();
          ctx.moveTo(pL.sx, pL.sy); ctx.lineTo(pTL.sx, pTL.sy);
          ctx.lineTo(pTR.sx, pTR.sy); ctx.lineTo(pR.sx, pR.sy);
          ctx.stroke();
        } else if (e.kind === 3) {
          // Boost Ring
          ctx.strokeStyle = pal.ring;
          ctx.lineWidth = Math.max(2, sz * 0.14);
          ctx.beginPath();
          ctx.arc(p.sx, p.sy, sz * 1.15, 0, Math.PI * 2);
          ctx.stroke();
        } else if (e.kind === 5) {
          // Enemy Plasma
          ctx.fillStyle = pal.plasma;
          ctx.beginPath();
          ctx.arc(p.sx, p.sy, Math.max(3, sz * 0.36), 0, Math.PI * 2);
          ctx.fill();
        } else {
          // Enemy Fighter (low-poly faceted)
          const col = e.kind === 1 ? pal.enemy1 : pal.enemy2;
          poly([
            [p.sx, p.sy - sz * 0.6],
            [p.sx - sz * 1.2, p.sy + sz * 0.3],
            [p.sx, p.sy + sz * 0.1],
            [p.sx + sz * 1.2, p.sy + sz * 0.3]
          ], col, "#0f172a");
          poly([
            [p.sx, p.sy - sz * 0.3],
            [p.sx - sz * 0.35, p.sy + sz * 0.45],
            [p.sx + sz * 0.35, p.sy + sz * 0.45]
          ], "#f8fafc", "#0f172a");
        }
      }

      // Boss Dreadnought
      if (rd(56) === 1) {
        const bx = rd(80), by = rd(88), bz = rd(96);
        const bp = proj(bx, by, bz, w, h, px, py);
        const bs = Math.max(18, bp.scale * 1.15);
        poly([
          [bp.sx - bs * 1.6, bp.sy],
          [bp.sx - bs * 0.9, bp.sy - bs * 0.75],
          [bp.sx + bs * 0.9, bp.sy - bs * 0.75],
          [bp.sx + bs * 1.6, bp.sy],
          [bp.sx + bs * 0.9, bp.sy + bs * 0.75],
          [bp.sx - bs * 0.9, bp.sy + bs * 0.75]
        ], "#334155", pal.boss);
        // Glowing core
        ctx.fillStyle = pal.boss;
        ctx.beginPath();
        ctx.arc(bp.sx, bp.sy, bs * 0.38, 0, Math.PI * 2);
        ctx.fill();
        // Boss HP bar
        const hpRatio = Math.max(0, rd(64) / Math.max(1, rd(72)));
        ctx.fillStyle = "rgba(0,0,0,0.65)";
        ctx.fillRect(w * 0.25, 18, w * 0.5, 10);
        ctx.fillStyle = pal.boss;
        ctx.fillRect(w * 0.25, 18, w * 0.5 * hpRatio, 10);
        ctx.fillStyle = "#ffffff";
        ctx.font = "bold 11px monospace";
        ctx.fillText("IRON CORE DREADNOUGHT", w * 0.25, 14);
      }

      // Player Lasers
      ctx.strokeStyle = pal.laser;
      ctx.lineWidth = 3;
      for (let i = 0; i < 16; i++) {
        const lb = 1024 + i * 40;
        if (rd(lb) === 1) {
          const lx = rd(lb + 8), ly = rd(lb + 16), lz = rd(lb + 24);
          const p1 = proj(lx, ly, lz, w, h, px, py);
          const p2 = proj(lx, ly, lz + 1900, w, h, px, py);
          ctx.beginPath(); ctx.moveTo(p1.sx, p1.sy); ctx.lineTo(p2.sx, p2.sy); ctx.stroke();
        }
      }

      // Particles
      for (let i = 0; i < 32; i++) {
        const pb = 4096 + i * 48;
        if (rd(pb) === 1) {
          const pp = proj(rd(pb + 8), rd(pb + 16), rd(pb + 24), w, h, px, py);
          const life = rd(pb + 32);
          const cid = rd(pb + 40);
          ctx.fillStyle = cid === 4 ? pal.ring : (cid === 3 ? pal.laser : pal.arwingAccent);
          ctx.globalAlpha = Math.min(1, life / 20);
          const r = Math.max(2, pp.scale * 0.16);
          ctx.fillRect(pp.sx - r, pp.sy - r, r * 2, r * 2);
          ctx.globalAlpha = 1;
        }
      }

      // Draw player Arwing
      if (rd(168) === 0) {
        drawArwing(px, py, pvx, pvy, rollT, rollDir, w, h, pal);
      }

      // Flashes
      if (hitFlash > 0) {
        ctx.fillStyle = `rgba(239,68,68,${hitFlash * 0.035})`;
        ctx.fillRect(0, 0, w, h);
      }
      if (bombFlash > 0) {
        ctx.fillStyle = `rgba(56,189,248,${bombFlash * 0.03})`;
        ctx.fillRect(0, 0, w, h);
      }

      // Overlay banners
      if (rd(176) === 1) {
        ctx.fillStyle = "rgba(0,0,0,0.42)";
        ctx.fillRect(0, h - 42, w, 42);
        ctx.fillStyle = pal.hud;
        ctx.font = "bold 13px monospace";
        ctx.textAlign = "center";
        ctx.fillText("AUTOPILOT DEMO  //  CLICK VIEWPORT OR 'LAUNCH SORTIE' TO PLAY  (WASD + SPACE + SHIFT ROLL + B NOVA)", w / 2, h - 16);
        ctx.textAlign = "left";
      } else if (rd(168) !== 0) {
        ctx.fillStyle = "rgba(0,0,0,0.65)";
        ctx.fillRect(0, 0, w, h);
        ctx.fillStyle = "#f87171";
        ctx.font = "bold 28px monospace";
        ctx.textAlign = "center";
        ctx.fillText("ARWING DOWN — SORTIE COMPLETE", w / 2, h / 2 - 12);
        ctx.fillStyle = "#ffffff";
        ctx.font = "14px monospace";
        ctx.fillText(`FINAL SCORE: ${rd(8)}  //  PRESS R OR CLICK TO RELAUNCH`, w / 2, h / 2 + 20);
        ctx.textAlign = "left";
      }

      ctx.restore();

      // Update DOM HUD
      if (hudScore) hudScore.textContent = String(rd(8)).padStart(6, "0");
      if (hudWave) hudWave.textContent = "W-" + String(rd(48)).padStart(2, "0");
      if (hudShield) hudShield.textContent = rd(24) + "%";
      if (hudBombs) hudBombs.textContent = String(rd(40));
      if (hudMode) hudMode.textContent = rd(176) === 1 ? "AI AUTOPILOT" : (rd(168) ? "DOWN" : "LIVE PILOT");
      if (btnStart) btnStart.textContent = rd(176) === 1 ? "LAUNCH SORTIE" : "AUTOPILOT";

      requestAnimationFrame(frame);
    }

    requestAnimationFrame(frame);
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", mountStarfox);
  } else {
    mountStarfox();
  }
})();
