import { Suspense } from 'react'
import { BrowserRouter, Navigate, Route, Routes } from 'react-router-dom'
import { ConfigProvider, Spin } from 'antd'
import zhCN from 'antd/locale/zh_CN'
import LobbyPage from './pages/LobbyPage'
import GamePage from './pages/GamePage'
import CalculatorPage from './pages/CalculatorPage'
import CalculatorV2Page from './pages/CalculatorV2Page'
import ReplayPage from './pages/ReplayPage'
import StatsPage from './pages/StatsPage'

const appTheme = {
  token: {
    colorPrimary: '#1890ff',
  },
}

function LoadingScreen() {
  return (
    <div
      style={{
        display: 'flex',
        justifyContent: 'center',
        alignItems: 'center',
        height: '100vh',
      }}
    >
      <Spin size="large" />
    </div>
  )
}

function App() {
  return (
    <ConfigProvider locale={zhCN} theme={appTheme}>
      <BrowserRouter basename="/">
        <Suspense fallback={<LoadingScreen />}>
          <Routes>
            <Route path="/" element={<LobbyPage />} />
            <Route path="/game" element={<GamePage />} />
            <Route path="/game/:sessionId" element={<GamePage />} />
            <Route path="/replay" element={<ReplayPage />} />
            <Route
              path="/stats"
              element={<StatsPage />}
            />
            <Route
              path="/calc"
              element={<CalculatorPage />}
            />
            <Route
              path="/calc-v2"
              element={<CalculatorV2Page />}
            />
            <Route path="*" element={<Navigate to="/" replace />} />
          </Routes>
        </Suspense>
      </BrowserRouter>
    </ConfigProvider>
  )
}

export default App
