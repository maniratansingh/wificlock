import { StrictMode } from 'react'
import { createRoot } from 'react-dom/client'
import App from './App'
import '@adit_firdaus/may-ui/styles.css'
import './styles.css'

createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <App />
  </StrictMode>,
)
