#pragma once

const char logs_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="pt-br">

<head>
        <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <meta name="description" content="Painel de controle de irrigação IrrigaSolo.">
    <style>
        :root {
            --bg-color: #0f172a;
            --card-bg: rgba(30, 41, 59, 0.7);
            --border-color: rgba(255, 255, 255, 0.1);
            --text-primary: #f8fafc;
            --text-secondary: #94a3b8;
            --primary: #10b981;
            --primary-hover: #059669;
            --danger: #ef4444;
            --danger-hover: #dc2626;
            --shadow: 0 10px 15px -3px rgba(0, 0, 0, 0.3);
            --glow-green: 0 0 15px rgba(16, 185, 129, 0.4);
            --glow-red: 0 0 15px rgba(239, 68, 68, 0.4);
        }

        * {
            box-sizing: border-box;
            margin: 0;
            padding: 0;
        }

        body {
            font-family: 'Outfit', -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
            background: radial-gradient(circle at top, #1e293b, #0f172a);
            color: var(--text-primary);
            min-height: 100vh;
            display: flex;
            flex-direction: column;
            align-items: center;
            padding: 20px;
        }

        .container {
            width: 100%;
            max-width: 600px;
            margin-top: 20px;
        }

        header {
            text-align: center;
            margin-bottom: 30px;
        }

        h1 {
            font-size: 2.2rem;
            font-weight: 700;
            background: linear-gradient(to right, #10b981, #34d399);
            -webkit-background-clip: text;
            -webkit-text-fill-color: transparent;
            margin-bottom: 5px;
        }

        .subtitle {
            color: var(--text-secondary);
            font-size: 0.95rem;
            letter-spacing: 0.5px;
        }

        .card {
            background: var(--card-bg);
            backdrop-filter: blur(12px);
            -webkit-backdrop-filter: blur(12px);
            border: 1px solid var(--border-color);
            border-radius: 16px;
            padding: 24px;
            margin-bottom: 20px;
            box-shadow: var(--shadow);
            transition: transform 0.2s ease, border-color 0.2s ease;
        }

        .card:hover {
            border-color: rgba(16, 185, 129, 0.3);
        }

        h2 {
            font-size: 1.25rem;
            margin-bottom: 15px;
            border-left: 4px solid var(--primary);
            padding-left: 10px;
            color: var(--text-primary);
        }

        .btn-submit {
            width: 100%;
            padding: 14px;
            background-color: var(--primary);
            color: #ffffff;
            border: none;
            border-radius: 8px;
            font-size: 1rem;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.2s ease;
            margin-top: 10px;
        }

        .btn-submit:hover {
            background-color: var(--primary-hover);
            box-shadow: var(--glow-green);
            transform: translateY(-1px);
        }

        .btn-submit:active {
            transform: translateY(1px);
        }

        .btn-submit:disabled {
            background-color: #475569;
            cursor: not-allowed;
            transform: none;
            box-shadow: none;
        }

        /* Estilos dos botões de canais e status */
        .status-row {
            display: flex;
            justify-content: space-between;
            align-items: center;
            padding: 12px 0;
            border-bottom: 1px solid rgba(255, 255, 255, 0.05);
        }

        .status-row:last-child {
            border-bottom: none;
            padding-bottom: 0;
        }

        .status-label {
            color: var(--text-secondary);
            font-weight: 500;
        }

        .status-value {
            font-weight: 600;
            font-size: 1.1rem;
        }

        .status-badge {
            padding: 4px 10px;
            border-radius: 9999px;
            font-size: 0.8rem;
            font-weight: 600;
            text-transform: uppercase;
        }

        .badge-connected {
            background-color: rgba(16, 185, 129, 0.2);
            color: var(--primary);
            border: 1px solid rgba(16, 185, 129, 0.3);
        }

        .badge-disconnected {
            background-color: rgba(239, 68, 68, 0.2);
            color: var(--danger);
            border: 1px solid rgba(239, 68, 68, 0.3);
        }

        .datetime-display {
            text-align: center;
        }

        .time-large {
            font-size: 3rem;
            font-weight: 700;
            letter-spacing: -1px;
            color: var(--text-primary);
            text-shadow: 0 0 20px rgba(255, 255, 255, 0.1);
            line-height: 1.1;
        }

        .date-sub {
            color: var(--text-secondary);
            font-size: 1.1rem;
            margin-top: 5px;
        }

        .channel-control {
            display: flex;
            align-items: center;
            justify-content: space-between;
            margin-bottom: 15px;
            padding: 15px;
            border-radius: 12px;
            background: rgba(255, 255, 255, 0.02);
            border: 1px solid rgba(255, 255, 255, 0.05);
        }

        .channel-info {
            display: flex;
            flex-direction: column;
        }

        .channel-name {
            font-size: 1.1rem;
            font-weight: 600;
        }

        .channel-status {
            font-size: 0.85rem;
            margin-top: 3px;
        }

        .status-on {
            color: var(--primary);
            font-weight: 600;
            text-shadow: var(--glow-green);
        }

        .status-off {
            color: var(--text-secondary);
        }

        .btn-group {
            display: flex;
            gap: 8px;
        }

        .btn-on {
            padding: 8px 16px;
            border-radius: 8px;
            font-weight: 600;
            font-size: 0.9rem;
            cursor: pointer;
            transition: all 0.2s ease;
            border: none;
            background-color: var(--primary);
            color: #ffffff;
        }

        .btn-on:hover {
            background-color: var(--primary-hover);
            box-shadow: var(--glow-green);
            transform: translateY(-1px);
        }

        .btn-off {
            padding: 8px 16px;
            border-radius: 8px;
            font-weight: 600;
            font-size: 0.9rem;
            cursor: pointer;
            transition: all 0.2s ease;
            border: none;
            background-color: var(--danger);
            color: #ffffff;
        }

        .btn-off:hover {
            background-color: var(--danger-hover);
            box-shadow: var(--glow-red);
            transform: translateY(-1px);
        }

        .nav-links {
            display: grid;
            grid-template-columns: 1fr 1fr;
            gap: 12px;
            margin-top: 10px;
        }

        .nav-btn {
            display: flex;
            justify-content: center;
            align-items: center;
            padding: 14px;
            background: var(--card-bg);
            border: 1px solid var(--border-color);
            border-radius: 12px;
            color: var(--text-primary);
            text-decoration: none;
            font-weight: 600;
            font-size: 1rem;
            transition: all 0.2s ease;
            box-shadow: var(--shadow);
        }

        .nav-btn:hover {
            border-color: var(--primary);
            background: rgba(16, 185, 129, 0.1);
            color: var(--primary);
            transform: translateY(-2px);
        }

        .control-title {
            margin-bottom: 15px;
            font-weight: 600;
        }

        .msg-feedback {
            text-align: center;
            padding: 10px;
            margin-top: 10px;
            border-radius: 8px;
            font-weight: 600;
            display: none;
        }

        .msg-sucesso {
            background-color: rgba(16, 185, 129, 0.15);
            color: var(--primary);
            border: 1px solid rgba(16, 185, 129, 0.3);
        }

        .msg-erro {
            background-color: rgba(239, 68, 68, 0.15);
            color: var(--danger);
            border: 1px solid rgba(239, 68, 68, 0.3);
        }

        .msg-aviso {
            background-color: rgba(245, 158, 11, 0.15);
            color: #f59e0b;
            border: 1px solid rgba(245, 158, 11, 0.3);
        }

        .nav-back {
            display: flex;
            justify-content: center;
            align-items: center;
            padding: 12px;
            background: transparent;
            border: 1px solid var(--border-color);
            border-radius: 8px;
            color: var(--text-secondary);
            text-decoration: none;
            font-weight: 600;
            font-size: 0.95rem;
            transition: all 0.2s ease;
            text-align: center;
        }

        .nav-back:hover {
            border-color: rgba(255, 255, 255, 0.3);
            color: var(--text-primary);
            background: rgba(255, 255, 255, 0.05);
        }

        footer {
            margin-top: 40px;
            text-align: center;
            color: var(--text-secondary);
            font-size: 0.8rem;
        }
    </style>

    <title>IrrigaSolo - Logs de Eventos</title>
    <style>
        .log-box {
            background: rgba(15, 23, 42, 0.85);
            border: 1px solid var(--border-color);
            border-radius: 10px;
            padding: 14px;
            max-height: 420px;
            overflow-y: auto;
            font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
            font-size: 0.8rem;
            line-height: 1.45;
            color: #e2e8f0;
            white-space: pre-wrap;
            word-break: break-word;
        }

        .actions-row {
            display: grid;
            grid-template-columns: 1fr 1fr;
            gap: 10px;
            margin-bottom: 16px;
        }

        .btn-clear {
            background-color: var(--danger) !important;
        }

        .btn-clear:hover {
            background-color: var(--danger-hover) !important;
            box-shadow: var(--glow-red) !important;
        }
    </style>
</head>

<body>
    <div class="container">
        <header>
            <h1 id="titulo_logs">Logs do Sistema</h1>
            <div class="subtitle" id="subtitulo_logs">Histórico persistente de eventos e segurança</div>
        </header>

        <div class="card" id="card_logs">
            <h2>Eventos Registrados (Flash LittleFS)</h2>
            <pre class="log-box" id="painel_logs">Carregando registros...</pre>
        </div>

        <div class="msg-feedback" id="msg_feedback"></div>

        <div class="actions-row">
            <button class="btn-submit" id="btn_atualizar_logs" onclick="carregarLogs()">🔄 Atualizar</button>
            <button class="btn-submit btn-clear" id="btn_limpar_logs" onclick="limparLogs()">🗑️ Limpar Logs</button>
        </div>

        <a href="/" class="nav-back" id="link_voltar_painel">⬅ Voltar ao Painel</a>

                <footer>IrrigaSolo v1.0 • @copyright Ronaldo Borges - 2026</footer>

    </div>

    <script>
        function exibirMensagem(texto, classeCss) {
            var el = document.getElementById('msg_feedback');
            el.style.display = 'block';
            el.className = 'msg-feedback ' + classeCss;
            el.innerText = texto;
            setTimeout(function () { el.style.display = 'none'; }, 4000);
        }

        function carregarLogs() {
            var painel = document.getElementById('painel_logs');
            fetch('/api/logs', { cache: 'no-store' })
                .then(function (r) { return r.text(); })
                .then(function (texto) {
                    painel.textContent = texto || 'Nenhum evento registrado.';
                    painel.scrollTop = painel.scrollHeight;
                })
                .catch(function () {
                    painel.textContent = 'Erro ao consultar /api/logs no dispositivo.';
                });
        }

        function limparLogs() {
            if (!confirm('Deseja apagar todo o histórico de logs armazenado na Flash?')) {
                return;
            }
            fetch('/api/logs/clear', { method: 'POST' })
                .then(function (r) {
                    if (r.ok) {
                        exibirMensagem('✅ Histórico limpo com sucesso.', 'msg-sucesso');
                        carregarLogs();
                    } else {
                        exibirMensagem('❌ Falha ao limpar histórico.', 'msg-erro');
                    }
                })
                .catch(function () {
                    exibirMensagem('❌ Erro de comunicação com o dispositivo.', 'msg-erro');
                });
        }

        window.onload = carregarLogs;
    </script>
</body>

</html>

)rawliteral";
