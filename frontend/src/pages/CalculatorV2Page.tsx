import { useEffect, useMemo, useRef, useState, type CSSProperties, type ReactNode } from 'react'
import {
  Alert,
  Button,
  Card,
  Checkbox,
  Col,
  Divider,
  Layout,
  Modal,
  Radio,
  Row,
  Space,
  Typography,
} from 'antd'
import {
  ArrowLeftOutlined,
  CalculatorOutlined,
  // ClearOutlined,
  InfoCircleOutlined,
} from '@ant-design/icons'
import { useNavigate } from 'react-router-dom'

import { TILE_SEP, TILE_WIDTH, WIND_LABELS, tileIdToAlias, tileSortKey } from '../game/scene/constants'
import { ApiError, apiRequest } from '../lib/backend'
import './CalculatorV2Page.css'

const { Header, Content } = Layout
const { Text, Title } = Typography

// ── Tile model ────────────────────────────────────────────────────────
// Same encoding and assets as the game scene.
const SUIT_MAN = 0b01000000
const SUIT_PIN = 0b01100000
const SUIT_SOU = 0b11000000
const SUIT_HONOR = 0b10100000
const SUIT_MASK = 0b11100000
const NUMBER_MASK = 0b00001111

const SUIT_ROWS: { key: 'm' | 'p' | 's'; label: string; bits: number }[] = [
  { key: 'm', label: '万', bits: SUIT_MAN },
  { key: 'p', label: '筒', bits: SUIT_PIN },
  { key: 's', label: '索', bits: SUIT_SOU },
]

// z1..z7: winds use suit 0b1010, dragons 0b1011, so 中 is 5 and 白 is 7.
const HONOR_SYMBOLS = ['E', 'S', 'W', 'N', 'C', 'F', 'P']
const HONOR_NAMES = ['東', '南', '西', '北', '中', '發', '白']
/** Seat wind markers understood by the backend parser. */
const SEAT_WIND_MARKERS = ['!', '@', '#', '$']
/** Meld / drawn-tile separation, same ratio as the game scene. */
const TILE_GAP_RATIO = TILE_SEP / TILE_WIDTH

// ── Keyboard input ────────────────────────────────────────────────────
const SUIT_KEYS: { keys: string; bits: number }[] = [
  { keys: 'qwertyuio', bits: SUIT_MAN },
  { keys: 'asdfghjkl', bits: SUIT_PIN },
  { keys: 'zxcvbnm,.', bits: SUIT_SOU },
]

function buildKeyMap(): Map<string, number> {
  const map = new Map<string, number>()
  for (const row of SUIT_KEYS) {
    [...row.keys].forEach((key, index) => map.set(key, row.bits + index + 1))
  }
  ;[...'1234567'].forEach((key, index) => map.set(key, SUIT_HONOR + index + 1))
  return map
}

/** qwertyuio/asdfghjkl/zxcvbnm,. = 1-9m/p/s, 1-7 = ESWNCFP. */
const KEY_TO_TILE = buildKeyMap()
/** Alt + digit runs the matching action bar button; Shift + digit sets conditions. */
const ACTION_SHORTCUT_CODES = [
  'Digit1', 'Digit2', 'Digit3', 'Digit4', 'Digit5', 'Digit6', 'Digit7', 'Digit8',
]
/** Largest tile we draw; every tile shrinks from this when space is tight. */
const MAX_TILE_WIDTH = 32
/** Narrowest tile we still draw; below it the rows wrap instead. */
const MIN_TILE_WIDTH = 10
const MIN_MELD_TILE_WIDTH = 10
/** Palette geometry, mirroring `.calc2-palette__label` and `.calc2-palette__row`. */
const PALETTE_LABEL_WIDTH = 20
const PALETTE_GAP = 4
const PALETTE_COLUMNS = 9
const HAND_TILE_COUNT = 14

function tileSrc(tile: number): string {
  return `/textures/riichi-mahjong-tiles/Regular/${tileIdToAlias(tile)}.svg`
}

function tileName(tile: number): string {
  const suit = tile & SUIT_MASK
  const number = tile & NUMBER_MASK
  if (suit === SUIT_HONOR) return HONOR_NAMES[number - 1]
  const label = SUIT_ROWS.find((row) => row.bits === suit)?.label ?? '?'
  return `${number}${label}`
}

function tileSymbol(tile: number): string {
  const suit = tile & SUIT_MASK
  const number = tile & NUMBER_MASK
  if (suit === SUIT_HONOR) return HONOR_SYMBOLS[number - 1]
  if (suit === SUIT_MAN) return `${number}m`
  if (suit === SUIT_PIN) return `${number}p`
  return `${number}s`
}

// ── Hand model ────────────────────────────────────────────────────────
type MeldKind = 'chow' | 'pung' | 'kong' | 'concealed_kong'

interface Meld {
  id: number
  kind: MeldKind
  tiles: number[]
  /** Slot of the tile lying sideways (the claimed one); -1 when the meld has none. */
  sidewaysIndex: number
  /** Added kong (加杠): the fourth tile rests sideways on top of the meld. */
  stackedTile: number | null
}

/** Claimed kong (大明杠) slots, mirroring the reference picker's 3 layouts. */
const CLAIMED_KONG_SLOTS = [0, 1, 3] as const

/**
 * Reference layout rule (HandTilesLayout.calcPungHzIdx): which copy of the
 * claimed tile it is among the identical tiles decides where it lies sideways.
 */
function sidewaysIndexFor(tiles: number[], selectedIndex: number): number {
  const tile = tiles[selectedIndex]
  let position = 0
  for (let index = 0; index < selectedIndex; index += 1) {
    if (tiles[index] === tile) {
      position += 1
    }
  }
  return Math.min(position, 2)
}

/** Tiles shown in the meld row; an added kong's extra tile sits on top instead. */
function meldRowTiles(meld: Meld): number[] {
  return meld.stackedTile === null ? meld.tiles : meld.tiles.slice(0, -1)
}

function meldUnits(meld: Meld): number {
  return meldRowTiles(meld).reduce(
    (total, _tile, index) => total + (index === meld.sidewaysIndex ? 4 / 3 : 1),
    0,
  )
}

const MELD_LABELS: Record<MeldKind, string> = {
  chow: '吃',
  pung: '碰',
  kong: '明杠',
  concealed_kong: '暗杠',
}

interface WinFlags {
  selfDrawn: boolean
  kongRelated: boolean
  lastTile: boolean
  heavenly: boolean
  seatWind: number
}

const DEFAULT_FLAGS: WinFlags = {
  selfDrawn: false,
  kongRelated: false,
  lastTile: false,
  heavenly: false,
  seatWind: 0,
}

/** One button of the input action bar; the first ones also answer to Alt + digit. */
interface HandAction {
  label: string
  /** Key hint for the tooltip, e.g. `Alt+1` or `Delete`. */
  hint: string
  disabled: boolean
  onClick: () => void
  icon?: ReactNode
  danger?: boolean
}

/** Hand conditions toggled by Shift + 5-8. */
const CONDITION_KEYS = ['selfDrawn', 'kongRelated', 'lastTile', 'heavenly'] as const

/** Help table: the key(s) and what they do. */
const SHORTCUT_ROWS: { keys: ReactNode; action: string }[] = [
  { keys: <code>qwertyuio</code>, action: '输入 1-9 万' },
  { keys: <code>asdfghjkl</code>, action: '输入 1-9 筒' },
  { keys: <code>zxcvbnm,.</code>, action: '输入 1-9 索' },
  { keys: <code>1234567</code>, action: '输入 東 南 西 北 中 發 白' },
  { keys: <><code>←</code> <code>→</code></>, action: '移动光标' },
  { keys: <code>↑</code>, action: '光标移入鸣牌行' },
  { keys: <code>↓</code>, action: '光标移回手牌行' },
  { keys: <code>Backspace</code>, action: '删除光标前的牌' },
  { keys: <code>Delete</code>, action: '删除光标处的牌 / 移除选中鸣牌' },
  { keys: <code>Alt+1</code>, action: '吃 [1]23' },
  { keys: <code>Alt+2</code>, action: '吃 1[2]3' },
  { keys: <code>Alt+3</code>, action: '吃 12[3]' },
  { keys: <code>Alt+4</code>, action: '碰' },
  { keys: <code>Alt+5</code>, action: '明杠' },
  { keys: <code>Alt+6</code>, action: '暗杠' },
  { keys: <code>Alt+7</code>, action: '设为和张' },
  { keys: <code>Alt+8</code>, action: '排序' },
  { keys: <><code>Shift+1</code> – <code>Shift+4</code></>, action: '门风设为 東 / 南 / 西 / 北' },
  { keys: <code>Shift+5</code>, action: '切换 自摸 ' },
  { keys: <code>Shift+6</code>, action: '切换 杠上开花 | 抢杠' },
  { keys: <code>Shift+7</code>, action: '切换 海底捞月 | 河底捞鱼' },
  { keys: <code>Shift+8</code>, action: '切换 天和 | 地和' },
  { keys: <code>Esc</code>, action: '清空' },
  { keys: <code>Enter</code>, action: '计算番数' },
]

function countTile(tiles: number[], tile: number): number {
  return tiles.filter((candidate) => candidate === tile).length
}

/** Compacts tiles into `123m789s` groups plus honour letters, like the backend syntax. */
function groupTiles(tiles: number[]): string {
  const suits: Record<'m' | 'p' | 's', number[]> = { m: [], p: [], s: [] }
  const honours: string[] = []
  for (const tile of [...tiles].sort((left, right) => left - right)) {
    const suit = tile & SUIT_MASK
    const number = tile & NUMBER_MASK
    if (suit === SUIT_HONOR) {
      honours.push(HONOR_SYMBOLS[number - 1])
    } else if (suit === SUIT_MAN) {
      suits.m.push(number)
    } else if (suit === SUIT_PIN) {
      suits.p.push(number)
    } else {
      suits.s.push(number)
    }
  }

  let result = ''
  for (const key of ['m', 'p', 's'] as const) {
    if (suits[key].length > 0) {
      result += `${suits[key].join('')}${key}`
    }
  }
  return result + honours.join('')
}

function meldExpression(meld: Meld): string {
  // The claimed tile is drawn first in chows, but the expression stays ordered.
  const ordered = meld.kind === 'chow'
    ? [...meld.tiles].sort((left, right) => left - right)
    : meld.tiles
  const suit = ordered[0] & SUIT_MASK
  const body = suit === SUIT_HONOR
    ? ordered.map(tileSymbol).join('')
    : `${ordered.map((tile) => tile & NUMBER_MASK).join('')}${tileSymbol(ordered[0]).slice(-1)}`
  return meld.kind === 'concealed_kong' ? `[${body}]` : `(${body})`
}

function buildExpression(hand: number[], melds: Meld[], flags: WinFlags): string {
  if (hand.length === 0) {
    return ''
  }
  const standing = hand.slice(0, -1)
  const winTile = hand[hand.length - 1]
  let expression = melds.map(meldExpression).join('')
  expression += groupTiles(standing)
  expression += tileSymbol(winTile)
  if (flags.seatWind !== 0) {
    expression += SEAT_WIND_MARKERS[flags.seatWind]
  }
  if (flags.selfDrawn) expression += '%'
  if (flags.kongRelated) expression += '^'
  if (flags.lastTile) expression += '&'
  if (flags.heavenly) expression += '*'
  return expression
}

// ── Result parsing ────────────────────────────────────────────────────
interface CalcResult {
  fans: string[]
  /** Trailing text, e.g. `共 12.51 番 (471').` */
  summary: string
}

const FAN_SEPARATOR = '; \n'

function parseCalcResponse(payload: string): CalcResult | { error: string } {
  const text = payload.trim()
  const separator = text.indexOf(FAN_SEPARATOR)
  if (separator < 0) {
    return { error: text }
  }

  const fans = text
    .slice(0, separator)
    .split(',')
    .map((fan) => fan.trim())
    .filter((fan) => fan.length > 0)

  return {
    fans,
    summary: text.slice(separator + FAN_SEPARATOR.length).trim(),
  }
}

// ── Page ──────────────────────────────────────────────────────────────
export default function CalculatorV2Page() {
  const navigate = useNavigate()
  const [hand, setHand] = useState<number[]>([])
  const [melds, setMelds] = useState<Meld[]>([])
  /** Insertion cursor: an index in the hand, or one past the end for the shadow slot. */
  const [cursor, setCursor] = useState(0)
  /** Index of the selected meld while the cursor is on the meld line, else null. */
  const [meldCursor, setMeldCursor] = useState<number | null>(null)
  const [flags, setFlags] = useState<WinFlags>(DEFAULT_FLAGS)
  const [result, setResult] = useState<CalcResult | null>(null)
  const [error, setError] = useState('')
  const [loading, setLoading] = useState(false)
  const [helpOpen, setHelpOpen] = useState(false)
  const [meldsRowWidth, setMeldsRowWidth] = useState(0)
  const [paletteWidth, setPaletteWidth] = useState(0)
  const meldsRowRef = useRef<HTMLDivElement | null>(null)
  const paletteRef = useRef<HTMLDivElement | null>(null)

  const maxHand = 14 - melds.length * 3
  const hasMelds = melds.length > 0
  const isHandFull = hand.length >= maxHand
  /** The last tile only counts as the winning tile once the hand is complete. */
  const winTileIndex = isHandFull && hand.length > 0 ? hand.length - 1 : null
  const standing = winTileIndex === null ? hand : hand.slice(0, -1)
  const expression = buildExpression(hand, melds, flags)

  const usedTiles = useMemo(() => {
    const used = new Map<number, number>()
    for (const tile of [...hand, ...melds.flatMap((meld) => meld.tiles)]) {
      used.set(tile, (used.get(tile) ?? 0) + 1)
    }
    return used
  }, [hand, melds])

  const cursorIndex = Math.min(cursor, isHandFull ? Math.max(0, hand.length - 1) : hand.length)
  const isShadowCursor = cursorIndex === hand.length
  const cursorTile = isShadowCursor ? null : hand[cursorIndex] ?? null
  const cursorIsWinTile = winTileIndex !== null && cursorIndex === winTileIndex
  /** Index of the selected meld, or -1 while the cursor is on the hand line. */
  const meldCursorIndex = meldCursor === null || melds.length === 0
    ? -1
    : Math.min(meldCursor, melds.length - 1)
  const isMeldFocused = meldCursorIndex >= 0

  // Tiles shrink so that the 9 palette columns, or a whole 14 tile hand, still
  // fit on one line; the palette and hand always keep the same tile size.
  const paletteFit = paletteWidth > 0
    ? Math.floor(
        (paletteWidth - PALETTE_LABEL_WIDTH - PALETTE_GAP * PALETTE_COLUMNS) / PALETTE_COLUMNS,
      )
    : MAX_TILE_WIDTH
  const handFit = paletteWidth > 0
    ? Math.floor(paletteWidth / (HAND_TILE_COUNT + TILE_GAP_RATIO))
    : MAX_TILE_WIDTH
  const tileWidth = Math.max(MIN_TILE_WIDTH, Math.min(MAX_TILE_WIDTH, paletteFit, handFit))

  // Width of one meld tile so that all melds stay on a single line.
  const meldUnitTotal = melds.reduce((total, meld) => total + meldUnits(meld), 0)
  const meldTileWidth = meldsRowWidth > 0 && meldUnitTotal > 0
    ? Math.max(
        MIN_MELD_TILE_WIDTH,
        // A little slack keeps the hover-only remove button inside the card.
        Math.min(tileWidth, Math.floor((meldsRowWidth - 12) / meldUnitTotal)),
      )
    : tileWidth

  useEffect(() => {
    const node = paletteRef.current
    if (node === null) {
      return
    }
    const observer = new ResizeObserver((entries) => {
      setPaletteWidth(entries[0]?.contentRect.width ?? 0)
    })
    observer.observe(node)
    return () => observer.disconnect()
  }, [])

  useEffect(() => {
    const node = meldsRowRef.current
    if (node === null) {
      return
    }
    const observer = new ResizeObserver((entries) => {
      setMeldsRowWidth(entries[0]?.contentRect.width ?? 0)
    })
    observer.observe(node)
    return () => observer.disconnect()
  }, [hasMelds])

  function lastCursorSlot(): number {
    return isHandFull ? Math.max(0, hand.length - 1) : hand.length
  }

  function moveCursor(step: number) {
    // On the meld line left / right switch between the meld sets instead.
    if (isMeldFocused) {
      setMeldCursor(Math.max(0, Math.min(meldCursorIndex + step, melds.length - 1)))
      return
    }
    setCursor(Math.max(0, Math.min(cursorIndex + step, lastCursorSlot())))
  }

  /** Up moves the cursor onto the meld line, when there is a meld to select. */
  function focusMelds() {
    if (melds.length > 0) {
      setMeldCursor(Math.max(0, Math.min(meldCursor ?? 0, melds.length - 1)))
    }
  }

  /** Down returns the cursor to the hand line. */
  function focusHand() {
    setMeldCursor(null)
  }

  function resetResult() {
    setResult(null)
    setError('')
  }

  function touchHand() {
    resetResult()
  }

  function isPaletteTileDisabled(tile: number): boolean {
    const used = usedTiles.get(tile) ?? 0
    // The palette replaces the cursored tile in place, so its copy frees a slot.
    if (!isShadowCursor) {
      return used - (cursorTile === tile ? 1 : 0) >= 4
    }
    return used >= 4 || isHandFull
  }

  function addTile(tile: number) {
    // Drawing a tile always works on the hand line, so leave the meld line.
    focusHand()
    // The shadow slot appends; anywhere else the cursored tile is replaced.
    if (isShadowCursor) {
      if ((usedTiles.get(tile) ?? 0) >= 4 || isHandFull) {
        return
      }
      touchHand()
      setHand((current) => [...current, tile])
      focusShadow()
      return
    }
    if (cursorTile !== tile) {
      const used = (usedTiles.get(tile) ?? 0) - (cursorTile === tile ? 1 : 0)
      if (used >= 4) {
        return
      }
      touchHand()
      setHand((tiles) => tiles.map((value, index) => (index === cursorIndex ? tile : value)))
    }
    setCursor(Math.min(cursorIndex + 1, hand.length))
  }

  function removeTile(index: number) {
    touchHand()
    setHand((current) => current.filter((_, position) => position !== index))
    // Removing the last tile parks the cursor back in the shadow slot.
    setCursor(index)
  }

  /** Cursor on a hand tile (or the shadow slot). */
  function selectHandTile(index: number) {
    focusHand()
    setCursor(index)
  }

  /** Delete at the cursor: the selected meld, or the cursored hand tile. */
  function deleteAtCursor() {
    if (isMeldFocused) {
      // A declared meld is discarded outright, not returned to the hand.
      removeMeld(melds[meldCursorIndex].id)
      focusHand()
      return
    }
    if (!isShadowCursor) {
      removeTile(cursorIndex)
    }
  }

  /** Shift + 5-8 toggles one hand condition. */
  function toggleCondition(key: (typeof CONDITION_KEYS)[number]) {
    resetResult()
    setFlags((current) => {
      const next: WinFlags = { ...current }
      next[key] = !next[key]
      return next
    })
  }

  function moveToWinTile(index: number) {
    if (winTileIndex === null || index === winTileIndex) {
      return
    }
    touchHand()
    setHand((current) => {
      const target = current[index]
      const rest = current.filter((_, position) => position !== index)
      return [...rest, target]
    })
    setCursor(hand.length - 1)
  }

  function sortHand() {
    if (hand.length <= 1) {
      return
    }
    touchHand()
    setHand((current) => {
      // Same order as the game scene: 万, 筒, 索, then honours.
      const sorted = (tiles: number[]) =>
        [...tiles].sort((left, right) => tileSortKey(left) - tileSortKey(right))
      // A complete hand keeps its winning tile last.
      if (winTileIndex === null) {
        return sorted(current)
      }
      return [...sorted(current.slice(0, -1)), current[current.length - 1]]
    })
  }

  function clearHand() {
    touchHand()
    setHand([])
    setMelds([])
    setCursor(0)
    focusHand()
  }

  /** After a meld the cursor waits in the shadow slot for the next tile. */
  function focusShadow() {
    focusHand()
    setCursor(Number.MAX_SAFE_INTEGER)
  }

  function canChow(variant: 0 | 1 | 2): boolean {
    if (cursorTile === null || cursorIsWinTile) {
      return false
    }
    const suit = cursorTile & SUIT_MASK
    if (suit === SUIT_HONOR) {
      return false
    }
    const number = cursorTile & NUMBER_MASK
    const needed = variant === 0
      ? [number + 1, number + 2]
      : variant === 1 ? [number - 1, number + 1] : [number - 2, number - 1]
    if (needed.some((value) => value < 1 || value > 9)) {
      return false
    }
    return needed.every((value) => standing.includes(suit | value))
  }

  function createChow(variant: 0 | 1 | 2) {
    if (cursorTile === null) {
      return
    }
    const suit = cursorTile & SUIT_MASK
    const number = cursorTile & NUMBER_MASK
    const needed = variant === 0
      ? [number + 1, number + 2]
      : variant === 1 ? [number - 1, number + 1] : [number - 2, number - 1]
    // Chows always show the claimed tile sideways on the left.
    const consumed = [cursorTile, ...needed.map((value) => suit | value)]
    removeFromHand(consumed)
    pushMeld('chow', consumed, 0, null)
  }

  function canPung(): boolean {
    if (cursorTile === null || cursorIsWinTile) {
      return false
    }
    return countTile(standing, cursorTile) >= 3
  }

  function createPung() {
    if (cursorTile === null) {
      return
    }
    const sideways = sidewaysIndexFor(hand, cursorIndex)
    const consumed = Array.from({ length: 3 }, () => cursorTile)
    removeFromHand(consumed)
    pushMeld('pung', consumed, sideways, null)
  }

  /** True when the cursored tile can become a kong: four copies in hand, or an existing pung. */
  function canKong(): boolean {
    if (cursorTile === null || cursorIsWinTile) {
      return false
    }
    if (countTile(standing, cursorTile) >= 4) {
      return true
    }
    return countTile(standing, cursorTile) >= 1 &&
      melds.some((meld) => meld.kind === 'pung' && meld.tiles[0] === cursorTile)
  }

  function createKong(kind: MeldKind) {
    if (cursorTile === null) {
      return
    }
    if (kind === 'concealed_kong') {
      const consumed = Array.from({ length: 4 }, () => cursorTile)
      removeFromHand(consumed)
      pushMeld('concealed_kong', consumed, -1, null)
      return
    }
    if (countTile(standing, cursorTile) >= 4) {
      // Claimed kong (大明杠): the claimed tile lies sideways in one of 3 slots.
      const slot = CLAIMED_KONG_SLOTS[sidewaysIndexFor(hand, cursorIndex)] ?? 0
      const consumed = Array.from({ length: 4 }, () => cursorTile)
      removeFromHand(consumed)
      pushMeld('kong', consumed, slot, null)
      return
    }
    // Added kong (加杠): promote an existing pung and rest the fourth tile on top.
    const target = melds.find(
      (meld) => meld.kind === 'pung' && meld.tiles[0] === cursorTile,
    )
    if (!target || countTile(standing, cursorTile) < 1) {
      return
    }
    touchHand()
    removeFromHand([cursorTile])
    setMelds((current) => current.map((meld) => (meld.id === target.id
      ? { ...meld, kind: 'kong' as MeldKind, tiles: [...meld.tiles, cursorTile], stackedTile: cursorTile }
      : meld)))
    focusShadow()
  }

  function removeFromHand(tiles: number[]) {
    setHand((current) => {
      const remaining = [...current]
      for (const tile of tiles) {
        const index = remaining.indexOf(tile)
        if (index >= 0) {
          remaining.splice(index, 1)
        }
      }
      return remaining
    })
  }

  function pushMeld(
    kind: MeldKind,
    tiles: number[],
    sidewaysIndex: number,
    stackedTile: number | null,
  ) {
    touchHand()
    setMelds((current) => [
      ...current,
      {
        id: current.length > 0 ? Math.max(...current.map((meld) => meld.id)) + 1 : 1,
        kind,
        tiles,
        sidewaysIndex,
        stackedTile,
      },
    ])
    focusShadow()
  }

  /** Removes a declared meld, discarding its tiles along with it. */
  function removeMeld(id: number) {
    touchHand()
    setMelds((current) => current.filter((meld) => meld.id !== id))
  }

  async function calculate() {
    const payload = expression.trim()
    if (payload.length === 0) {
      setError('请先输入手牌.')
      setResult(null)
      return
    }
    if (hand.length + melds.length * 3 !== 14) {
      setError(`牌张数错误.`)
      setResult(null)
      return
    }

    setLoading(true)
    setError('')
    setResult(null)
    try {
      const response = await apiRequest<string>('/calc', {
        method: 'POST',
        body: { expression: payload },
      })
      const parsed = parseCalcResponse(response)
      if ('error' in parsed) {
        setError(parsed.error)
      } else {
        setResult(parsed)
      }
    } catch (caughtError) {
      setError(
        caughtError instanceof ApiError
          ? caughtError.message
          : '无法连接到计算服务，请稍后重试.',
      )
    } finally {
      setLoading(false)
    }
  }

  // Action bar, in display order; the first eight answer to Alt + 1-8.
  const actions: HandAction[] = [
    { label: '吃 [1]23', hint: 'Alt+1', disabled: isMeldFocused || !canChow(0), onClick: () => createChow(0) },
    { label: '吃 1[2]3', hint: 'Alt+2', disabled: isMeldFocused || !canChow(1), onClick: () => createChow(1) },
    { label: '吃 12[3]', hint: 'Alt+3', disabled: isMeldFocused || !canChow(2), onClick: () => createChow(2) },
    { label: '碰', hint: 'Alt+4', disabled: isMeldFocused || !canPung(), onClick: createPung },
    {
      label: '明杠',
      hint: 'Alt+5',
      disabled: isMeldFocused || !canKong(),
      onClick: () => createKong('kong'),
    },
    {
      label: '暗杠',
      hint: 'Alt+6',
      disabled: isMeldFocused || !canKong(),
      onClick: () => createKong('concealed_kong'),
    },
    {
      label: '设为和张',
      hint: 'Alt+7',
      disabled: isMeldFocused || winTileIndex === null || isShadowCursor ||
        cursorIndex === winTileIndex,
      onClick: () => moveToWinTile(cursorIndex),
    },
    { label: '排序', hint: 'Alt+8', disabled: hand.length <= 1, onClick: sortHand },
    {
      label: '删除',
      hint: 'Delete',
      disabled: isShadowCursor && !isMeldFocused,
      onClick: deleteAtCursor,
    },
    { label: '清空', hint: 'Esc', disabled: false, onClick: clearHand },
  ]

  // Keyboard entry: tiles, cursor movement, deletions, conditions and the
  // action bar. Re-registered every render so the handler always closes over
  // the current hand, cursor and button state.
  useEffect(() => {
    function onKeyDown(event: KeyboardEvent) {
      if (event.ctrlKey || event.metaKey || event.repeat || helpOpen) {
        return
      }
      const target = event.target as HTMLElement | null
      if (target !== null &&
          (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA' || target.isContentEditable)) {
        return
      }
      // Alt + digit fires the action bar button in the same position.
      if (event.altKey) {
        const index = ACTION_SHORTCUT_CODES.indexOf(event.code)
        if (index < 0) {
          return
        }
        event.preventDefault()
        const action: HandAction | undefined = actions[index]
        if (action !== undefined && !action.disabled) {
          action.onClick()
        }
        return
      }
      // Shift + 1-4 picks the seat wind, Shift + 5-8 toggles a condition.
      if (event.shiftKey) {
        const index = ACTION_SHORTCUT_CODES.indexOf(event.code)
        if (index < 0) {
          return
        }
        event.preventDefault()
        if (index < WIND_LABELS.length) {
          resetResult()
          setFlags((current) => ({ ...current, seatWind: index }))
          return
        }
        toggleCondition(CONDITION_KEYS[index - WIND_LABELS.length])
        return
      }
      if (event.key === 'ArrowLeft') {
        event.preventDefault()
        moveCursor(-1)
        return
      }
      if (event.key === 'ArrowRight') {
        event.preventDefault()
        moveCursor(1)
        return
      }
      // Up enters the meld line, down returns to the hand line.
      if (event.key === 'ArrowUp') {
        event.preventDefault()
        focusMelds()
        return
      }
      if (event.key === 'ArrowDown') {
        event.preventDefault()
        focusHand()
        return
      }
      // Backspace removes the tile before the cursor.
      if (event.key === 'Backspace' && cursorIndex > 0 && !isMeldFocused) {
        event.preventDefault()
        removeTile(cursorIndex - 1)
        return
      }
      // Delete removes at the cursor, or dissolves the selected meld.
      if (event.key === 'Delete') {
        event.preventDefault()
        deleteAtCursor()
        return
      }
      if (event.key === 'Escape') {
        event.preventDefault()
        clearHand()
        return
      }
      if (event.key === 'Enter') {
        event.preventDefault()
        void calculate()
        return
      }
      const tile = KEY_TO_TILE.get(event.key.toLowerCase())
      if (tile === undefined) {
        return
      }
      event.preventDefault()
      addTile(tile)
    }

    window.addEventListener('keydown', onKeyDown)
    return () => window.removeEventListener('keydown', onKeyDown)
  })

  return (
    <Layout className="calc2-page">
      <Header className="calc2-page__header">
        <div className="calc2-page__header-bar">
          <Space>
            <Button type="text" icon={<ArrowLeftOutlined />} onClick={() => navigate('/')}>
              返回大厅
            </Button>
            <Title level={3} className="calc2-page__title">
              计算器
            </Title>
          </Space>
          <Button
            type="text"
            icon={<InfoCircleOutlined />}
            onClick={() => setHelpOpen(true)}
          >
            说明
          </Button>
        </div>
      </Header>

      <Content className="calc2-page__content">
        <div
          className="calc2-page__shell"
          style={{
            '--calc2-tile-w': `${tileWidth}px`,
            '--calc2-gap-ratio': String(TILE_GAP_RATIO),
          } as CSSProperties}
        >
          <Row gutter={[18, 18]}>
            <Col xs={24} lg={15}>
              <Card
                className="calc2-page__card"
                title={
                  <Space>
                    <span>手牌输入</span>
                    <Text type="secondary" className="calc2-page__counter">
                      {hand.length + melds.length * 3} / 14
                    </Text>
                  </Space>
                }
              >
                <div className="calc2-palette" ref={paletteRef}>
                  {SUIT_ROWS.map((row) => (
                    <div className="calc2-palette__row" key={row.key}>
                      {/* <span className="calc2-palette__label">{row.label}</span> */}
                      {Array.from({ length: 9 }, (_, index) => {
                        const tile = row.bits + index + 1
                        return (
                          <button
                            type="button"
                            key={tile}
                            className="calc2-tile calc2-tile--pick"
                            disabled={isPaletteTileDisabled(tile)}
                            title={`${tileName(tile)}（剩余 ${4 - (usedTiles.get(tile) ?? 0)} 张）`}
                            onClick={() => addTile(tile)}
                          >
                            <img src={tileSrc(tile)} alt={tileName(tile)} draggable={false} />
                          </button>
                        )
                      })}
                    </div>
                  ))}
                  <div className="calc2-palette__row">
                    {/* <span className="calc2-palette__label">字</span> */}
                    {Array.from({ length: 7 }, (_, index) => {
                      const tile = SUIT_HONOR + index + 1
                      return (
                        <button
                          type="button"
                          key={tile}
                          className="calc2-tile calc2-tile--pick"
                          disabled={isPaletteTileDisabled(tile)}
                          title={`${tileName(tile)}（剩余 ${4 - (usedTiles.get(tile) ?? 0)} 张）`}
                          onClick={() => addTile(tile)}
                        >
                          <img src={tileSrc(tile)} alt={tileName(tile)} draggable={false} />
                        </button>
                      )
                    })}
                  </div>
                </div>

                <Divider className="calc2-page__divider" />

                <div className="calc2-hand">
                  {hasMelds ? (
                    <div
                      className={`calc2-melds${melds.some((meld) => meld.stackedTile !== null) ? ' has-stack' : ''}`}
                      ref={meldsRowRef}
                      style={{ '--calc2-tile-w': `${meldTileWidth}px` } as CSSProperties}
                    >
                      {melds.map((meld, meldIndex) => (
                        <div
                          className={`calc2-meld${meldIndex === meldCursorIndex ? ' is-selected' : ''}${meld.stackedTile !== null ? ' is-stacked' : ''}`}
                          key={meld.id}
                          onClick={() => setMeldCursor(meldIndex)}
                        >
                          {meldRowTiles(meld).map((tile, index) => {
                            // Concealed kong (暗杠): A--A, the middle two tiles stay
                            // hidden behind the outer pair.
                            const covered = meld.kind === 'concealed_kong' &&
                              (index === 1 || index === 2)
                            return (
                              <span
                                key={`${tile}-${index}`}
                                className={`calc2-mtile${index === meld.sidewaysIndex ? ' is-rotated' : ''}`}
                              >
                                <span
                                  className={`calc2-tile${covered ? ' is-back' : ''}`}
                                  title={covered ? undefined : `${MELD_LABELS[meld.kind]} ${tileName(tile)}`}
                                >
                                  {covered
                                    ? null
                                    : <img src={tileSrc(tile)} alt={tileName(tile)} draggable={false} />}
                                </span>
                              </span>
                            )
                          })}
                          {meld.stackedTile !== null ? (
                            <span
                              className="calc2-mstack"
                              style={{ '--calc2-stack-index': meld.sidewaysIndex } as CSSProperties}
                            >
                              <span className="calc2-tile" title={`${MELD_LABELS[meld.kind]} ${tileName(meld.stackedTile)}`}>
                                <img src={tileSrc(meld.stackedTile)} alt={tileName(meld.stackedTile)} draggable={false} />
                              </span>
                            </span>
                          ) : null}
                          {/* <button
                            type="button"
                            className="calc2-meld__remove"
                            title="移除鸣牌"
                            onClick={(event) => {
                              event.stopPropagation()
                              removeMeld(meld.id)
                            }}
                          >
                            <ClearOutlined />
                          </button> */}
                        </div>
                      ))}
                    </div>
                  ) : null}

                  <div className={`calc2-hand__tiles${isHandFull ? ' is-full' : ''}`}>
                    {hand.map((tile, index) => {
                      const isWinTile = index === winTileIndex
                      const isCursor = index === cursorIndex && !isMeldFocused
                      return (
                        <button
                          type="button"
                          key={`${tile}-${index}`}
                          className={[
                            'calc2-tile',
                            'calc2-tile--hand',
                            isCursor ? 'is-selected' : '',
                            isWinTile ? 'is-win' : '',
                          ].filter(Boolean).join(' ')}
                          onClick={() => selectHandTile(index)}
                          title={isWinTile ? `${tileName(tile)}（和张）` : tileName(tile)}
                        >
                          <img src={tileSrc(tile)} alt={tileName(tile)} draggable={false} />
                        </button>
                      )
                    })}
                    {isHandFull ? null : (
                      <button
                        type="button"
                        className={`calc2-shadow${isShadowCursor && !isMeldFocused ? ' is-selected' : ''}`}
                        // title="插入位置"
                        onClick={() => selectHandTile(hand.length)}
                      />
                    )}
                  </div>
                </div>

                <Divider className="calc2-page__divider" />

                <Space wrap size={8} className="calc2-actions">
                  {actions.map((action) => (
                    <Button
                      key={action.label}
                      size="small"
                      icon={action.icon}
                      danger={action.danger}
                      disabled={action.disabled}
                      title={`${action.label} (${action.hint})`}
                      onClick={action.onClick}
                    >
                      {action.label}
                    </Button>
                  ))}
                </Space>
              </Card>
            </Col>

            <Col xs={24} lg={9}>
              <Card className="calc2-page__card" title="和牌条件">
                <Space direction="vertical" size={12} style={{ width: '100%' }}>
                  <Checkbox
                    checked={flags.selfDrawn}
                    onChange={(event) => {
                      setFlags((current) => ({ ...current, selfDrawn: event.target.checked }))
                      resetResult()
                    }}
                  >
                    自摸
                  </Checkbox>
                  <Checkbox
                    checked={flags.kongRelated}
                    onChange={(event) => {
                      setFlags((current) => ({ ...current, kongRelated: event.target.checked }))
                      resetResult()
                    }}
                  >
                    杠上开花 | 抢杠
                  </Checkbox>
                  <Checkbox
                    checked={flags.lastTile}
                    onChange={(event) => {
                      setFlags((current) => ({ ...current, lastTile: event.target.checked }))
                      resetResult()
                    }}
                  >
                    海底捞月 | 河底捞鱼
                  </Checkbox>
                  <Checkbox
                    checked={flags.heavenly}
                    onChange={(event) => {
                      setFlags((current) => ({ ...current, heavenly: event.target.checked }))
                      resetResult()
                    }}
                  >
                    天和 | 地和
                  </Checkbox>
                  <div>
                    <Text type="secondary" className="calc2-condition__label">门风</Text>
                    <Radio.Group
                      size="small"
                      value={flags.seatWind}
                      onChange={(event) => {
                        setFlags((current) => ({ ...current, seatWind: event.target.value }))
                        resetResult()
                      }}
                    >
                      {WIND_LABELS.map((label, index) => (
                        <Radio.Button key={label} value={index}>
                          {label}
                        </Radio.Button>
                      ))}
                    </Radio.Group>
                  </div>
                </Space>

                <Button
                  type="primary"
                  block
                  className="calc2-page__calculate"
                  icon={<CalculatorOutlined />}
                  loading={loading}
                  onClick={() => void calculate()}
                >
                  计算番数
                </Button>
              </Card>

              {error !== '' || result !== null ? (
                <Card className="calc2-page__card calc2-page__result" title="计算结果">
                  {error !== '' ? (
                    <Alert type="error" showIcon message={error} />
                  ) : null}

                  {result !== null ? (
                    <div className="calc2-result">
                      <div className="calc2-result__fans">{result.fans.join(', ')}</div>
                      <div className="calc2-result__summary">{result.summary}</div>
                    </div>
                  ) : null}
                </Card>
              ) : null}
            </Col>
          </Row>
        </div>
      </Content>

      <Modal
        title="算番说明"
        open={helpOpen}
        onCancel={() => setHelpOpen(false)}
        footer={null}
      >
        <table className="calc2-shortcuts">
          <thead>
            <tr>
              <th>按键</th>
              <th>功能</th>
            </tr>
          </thead>
          <tbody>
            {SHORTCUT_ROWS.map((row) => (
              <tr key={row.action}>
                <td>{row.keys}</td>
                <td>{row.action}</td>
              </tr>
            ))}
          </tbody>
        </table>
        {/* <ul className="calc2-help">
          <li>和张：手牌中最后一张为和张.</li>
          <li>鸣牌按 3 张计算，全手共需 14 张.</li>
        </ul> */}
      </Modal>
    </Layout>
  )
}
